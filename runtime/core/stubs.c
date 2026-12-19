/* stubs.c — offline-friendly implementations: Sysmodule, Power, DebugLed, ScreenShot, AppUtil
 * (savedata on a host dir), Net/NetCtl/Http/Ssl (no network), Np, NpTrophy (signed out, trophies
 * logged), minimal CommonDialog (immediately finished/OK; runtime/media may override). */
#include "rt.h"
#include "../platform.h"
#include <stdlib.h>
#include <sys/stat.h>
#include <errno.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#  include <direct.h>
#  include <io.h>
#  define mkdir1(p) _mkdir(p)
#else
#  include <fcntl.h>
#  include <unistd.h>
#  define mkdir1(p) mkdir((p), 0777)
#endif

static void ret0(GuestCtx *c) { RET(0); }

/* ---------------- Sysmodule / Power / misc ---------------- */
static void sm_Load(GuestCtx *c) { RT_LOGI("sceSysmoduleLoadModule(0x%04x)", ARG(0)); RET(0); }
static void sm_IsLoaded(GuestCtx *c) { RET(0); }

/* ---------------- AppUtil ---------------- */
static void au_SystemParamGetInt(GuestCtx *c) {
    uint32_t id = ARG(0), v = 0;
    switch (id) {
    case 1: {                                             /* LANG */
        v = 1;                                            /* English (US) */
        const char *lang = getenv("GR_LANG");
        if (lang) {
            char *end;
            long code = strtol(lang, &end, 10);
            if (end != lang && !*end && code >= 0 && code <= 19)
                v = (uint32_t)code;
        }
        RT_LOGI("Vita system language: %u", v);
        break;
    }
    case 2: v = 1; break;                                  /* ENTER_BUTTON: cross */
    default: v = 0;
    }
    if (ARG(1)) W32(c, ARG(1), v);
    RET(0);
}
static void save_path(char *out, size_t cap, const char *rel) {
    while (*rel == '/') rel++;
    snprintf(out, cap, "%s/save/%s", io_data_root(), rel);
}
static void mkparents(const char *path) {
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) if (*p == '/') { *p = 0; mkdir1(tmp); *p = '/'; }
}
#define SLOTPARAM_SIZE 0x34C
#define SAVE_SLOT_COUNT 20
_Static_assert(sizeof ((PlatSaveSlot *)0)->metadata == SLOTPARAM_SIZE, "slot metadata size mismatch");
static void slot_file(char *out, size_t cap, uint32_t id) { snprintf(out, cap, "%s/save/sce_sys/slot%u.bin", io_data_root(), id); }

static void payload_file(char *out, size_t cap, uint32_t id) { snprintf(out, cap, "%s/save/data%04u.bin", io_data_root(), id); }

static bool save_entry_exists(const char *path) {
    struct stat st;
#ifdef _WIN32
    return stat(path, &st) == 0;
#else
    return lstat(path, &st) == 0;
#endif
}

static FILE *save_open_regular(const char *path, uint64_t *size, bool *missing) {
#ifdef _WIN32
    FILE *f = fopen(path, "rb");
#else
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "rb");
    if (!f && fd >= 0) { close(fd); return NULL; }
#endif
    if (!f) {
        if (missing && errno == ENOENT) {
#ifdef _WIN32
            *missing = true;
#else
            /* A dangling native entry is not a missing native entry. */
            struct stat st;
            *missing = lstat(path, &st) != 0 && errno == ENOENT;
#endif
        }
        return NULL;
    }
#ifdef _WIN32
    struct __stat64 st;
    bool regular = _fstat64(_fileno(f), &st) == 0 && (st.st_mode & _S_IFMT) == _S_IFREG;
#else
    struct stat st;
    bool regular = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
#endif
    if (!regular) { fclose(f); return NULL; }
    if (size) *size = (uint64_t)st.st_size;
    return f;
}

static bool slot_has_title_or_year(const uint8_t *param) {
    return param[4] || param[0x30C] || param[0x30D];
}

/* The picker uses strict validation but keeps the bytes as stored on disk. */
enum SlotReadMode { SLOT_LEGACY, SLOT_REGULAR, SLOT_STRICT, SLOT_PICKER };

/* sdslot.dat coordinates: "SDSL" header, per-slot used bytes at 0x200,
 * 0x400-byte entries at 0x400 + id*0x400, each starting with the slot parameter. */
static bool sdslot_param(uint32_t id, uint8_t *out, enum SlotReadMode mode, bool *occupied) {
    if (id >= 256) return false;
    char sf[1024]; save_path(sf, sizeof sf, "sce_sys/sdslot.dat");
    FILE *f = mode == SLOT_LEGACY ? fopen(sf, "rb") : save_open_regular(sf, NULL, NULL);
    if (!f) return false;

    uint8_t hdr[8], scratch[SLOTPARAM_SIZE];
    uint8_t *param = out ? out : scratch;
    bool ok = fread(hdr, 1, sizeof hdr, f) == sizeof hdr && memcmp(hdr, "SDSL", 4) == 0;
    if (ok && (mode == SLOT_STRICT || mode == SLOT_PICKER)) {
        int used = fseek(f, 0x200 + (long)id, SEEK_SET) == 0 ? fgetc(f) : EOF;
        ok = used != EOF && used != 0;
        if (occupied) *occupied = ok;
    }
    ok = ok && fseek(f, 0x400 + (long)id * 0x400, SEEK_SET) == 0
         && fread(param, 1, SLOTPARAM_SIZE, f) == SLOTPARAM_SIZE && slot_has_title_or_year(param);
    fclose(f);
    if (ok && out && mode != SLOT_PICKER) {
        memset(out, 0, 4);
        memcpy(out + 0x31C, "GRSLOT2", 8);
    }
    return ok;
}

/* Regular reads preserve legacy metadata decoding but reject non-regular files.
 * Strict loads require a valid native record, or a used table record if absent. */
static bool slot_read_param(uint32_t id, uint8_t *out, enum SlotReadMode mode) {
    char sf[1024]; slot_file(sf, sizeof sf, id);
    bool missing = false, strict = mode == SLOT_STRICT || mode == SLOT_PICKER;
    uint64_t size;
    FILE *f = mode == SLOT_LEGACY ? fopen(sf, "rb") : save_open_regular(sf, &size, &missing);
    if (!f) return (!strict || missing) && sdslot_param(id, out, mode, NULL);

    size_t n = strict && size != SLOTPARAM_SIZE ? 0 : fread(out, 1, SLOTPARAM_SIZE, f);
    fclose(f);
    if (n < SLOTPARAM_SIZE) {
        if (strict) return false;
        memset(out + n, 0, SLOTPARAM_SIZE - n);
    }
    bool marked = memcmp(out + 0x31C, "GRSLOT2", 8) == 0;
    if (strict && (!slot_has_title_or_year(out) || (marked && (out[0] || out[1] || out[2] || out[3]))))
        return false;
    if (!marked && mode != SLOT_PICKER) memset(out, 0, 4);    /* Legacy native files stored status 1. */
    return true;
}

static bool slot_is_loadable(uint32_t id, uint8_t *param, enum SlotReadMode mode) {
    if (id >= SAVE_SLOT_COUNT || !slot_read_param(id, param, mode)) return false;

    char path[1024]; payload_file(path, sizeof path, id);
    uint64_t size;
    FILE *f = save_open_regular(path, &size, NULL);
    if (!f) return false;
    uint8_t header[16];
    bool ok = fread(header, 1, sizeof header, f) == sizeof header && memcmp(header, "ggdL", 4) == 0;
    fclose(f);
    if (!ok) return false;
    uint32_t declared = (uint32_t)header[8] | (uint32_t)header[9] << 8
                      | (uint32_t)header[10] << 16 | (uint32_t)header[11] << 24;
    return declared > sizeof header && declared <= size;
}
static void au_DataSave(GuestCtx *c) {
    /* (SceAppUtilSaveDataFileSlot *slot, SceAppUtilSaveDataDataSaveItem *items, uint num, mountPoint, SceSize *requiredKiB) */
    uint32_t slot = ARG(0), items = ARG(1), num = ARG(2);
    for (uint32_t i = 0; i < num; i++) {
        uint32_t it = items + i * 0x40;
        const char *rel = G2HS(R32(c, it));
        uint32_t buf = R32(c, it + 4), size = R32(c, it + 8);
        uint64_t off = R64(c, it + 0x10);
        int mode = (int)R32(c, it + 0x18);
        char host[1024]; save_path(host, sizeof host, rel ? rel : "");
        mkparents(host);
        if (mode == 2) { mkdir1(host); continue; }
        FILE *f = (mode == 1) ? fopen(host, "wb") : fopen(host, "r+b");
        if (!f) f = fopen(host, "w+b");
        if (!f) { RT_LOGE("savedata: cannot write %s", host); RET(0x80100606); return; }
        if (buf && size) {
#ifdef _WIN32
            _fseeki64(f, (long long)off, SEEK_SET);
#else
            fseeko(f, (off_t)off, SEEK_SET);
#endif
            fwrite(G2H(buf), 1, size, f);
        }
        fclose(f);
        RT_LOGI("savedata: saved %s (%u bytes @%llu mode %d)", rel, size, (unsigned long long)off, mode);
    }
    if (slot && R32(c, slot + 4)) {
        char sf[1024]; slot_file(sf, sizeof sf, R32(c, slot));
        mkparents(sf);
        uint8_t sp[SLOTPARAM_SIZE];
        memcpy(sp, G2H(R32(c, slot + 4)), SLOTPARAM_SIZE);
        memset(sp, 0, 4);                                   /* status = 0 (valid): save completed */
        memcpy(sp + 0x31C, "GRSLOT2", 8);                   /* marks files written by this runtime (older ones stored status 1) */
        time_t tt = time(NULL); struct tm *tmv = localtime(&tt);
        if (tmv) {                                          /* SceDateTime @0x30C */
            uint16_t dt[6] = { (uint16_t)(tmv->tm_year + 1900), (uint16_t)(tmv->tm_mon + 1), (uint16_t)tmv->tm_mday,
                               (uint16_t)tmv->tm_hour, (uint16_t)tmv->tm_min, (uint16_t)tmv->tm_sec };
            memcpy(sp + 0x30C, dt, sizeof dt); memset(sp + 0x318, 0, 4);
        }
        FILE *f = fopen(sf, "wb");
        if (f) { fwrite(sp, 1, SLOTPARAM_SIZE, f); fclose(f); }
        RT_LOGI("savedata: slot %u param written (%s)", R32(c, slot), f ? "ok" : "FAILED");
    }
    if (ARG(4)) W32(c, ARG(4), 0);
    RET(0);
}
static void au_SlotGetParam(GuestCtx *c) {
    uint8_t sp[SLOTPARAM_SIZE];
    bool ok = slot_read_param(ARG(0), sp, SLOT_LEGACY);
    RT_LOGI("savedata: SlotGetParam(slot %u) -> %s", ARG(0), ok ? "found" : "SLOT_NOT_FOUND");
    if (!ok) { RET(0x80100641); return; }   /* SLOT_NOT_FOUND */
    if (ARG(1)) memcpy(G2H(ARG(1)), sp, SLOTPARAM_SIZE);
    RET(0);
}
static void au_SlotSetParam(GuestCtx *c) {
    char sf[1024]; slot_file(sf, sizeof sf, ARG(0));
    struct stat st;
    if (stat(sf, &st) != 0 && !sdslot_param(ARG(0), NULL, SLOT_LEGACY, NULL)) { RET(0x80100641); return; }
    mkparents(sf);
    FILE *f = fopen(sf, "wb");
    if (f && ARG(1)) fwrite(G2H(ARG(1)), 1, SLOTPARAM_SIZE, f);
    if (f) fclose(f);
    RET(0);
}
static void au_DataRemove(GuestCtx *c) {
    /* (slot*, SceAppUtilSaveDataRemoveItem *items {dataPath, mode, reserved[36]} (0x2C?), num, mountPoint) */
    uint32_t items = ARG(1), num = ARG(2);
    for (uint32_t i = 0; i < num; i++) {
        const char *rel = G2HS(R32(c, items + i * 0x30));
        char host[1024]; save_path(host, sizeof host, rel ? rel : "");
        remove(host);
        RT_LOGI("savedata: removed %s", rel ? rel : "?");
    }
    RET(0);
}

/* GR_SAVE_SELFTEST=1: on sceAppUtilInit write slot 0 (+ data0000.bin / data0020.bin) through the real
 * sceAppUtilSaveDataDataSave path with synthetic data, to test save -> Continue without playing to an autosave. */
static void au_Init(GuestCtx *c) {
    if (getenv("GR_SAVE_SELFTEST")) {
        uint32_t sv[6]; memcpy(sv, c->r, sizeof sv); uint32_t sp13 = c->r[13];
        uint32_t slot = rt_galloc(16, 4), param = rt_galloc(SLOTPARAM_SIZE, 4), items = rt_galloc(0x80, 8);
        uint32_t data = rt_galloc(4096, 4), path0 = rt_galloc(32, 4), req = rt_galloc(4, 4), stk = rt_galloc(16, 8);
        memset(G2H(param), 0, SLOTPARAM_SIZE); memset(G2H(items), 0, 0x80);
        W32(c, param, 1); strcpy((char *)G2H(param) + 4, "Auto-Save");
        strcpy((char *)G2H(param) + 0x44, "Selftest save"); strcpy((char *)G2H(param) + 0xC4, "Synthetic");
        uint32_t dsz = 4096;
        for (int i = 0; i < 4096; i++) ((uint8_t *)G2H(data))[i] = (uint8_t)(i * 7);
        FILE *rf = strlen(getenv("GR_SAVE_SELFTEST")) > 1 ? fopen(getenv("GR_SAVE_SELFTEST"), "rb") : NULL;   /* value = path of a real data file */
        if (rf) { data = rt_galloc(1 << 20, 4); dsz = (uint32_t)fread(G2H(data), 1, 1 << 20, rf); fclose(rf); }
        strcpy((char *)G2H(path0), "data0000.bin");
        W32(c, slot, 0); W32(c, slot + 4, param);
        W32(c, items, path0); W32(c, items + 4, data); W32(c, items + 8, dsz); W32(c, items + 0x18, 1);
        c->r[0] = slot; c->r[1] = items; c->r[2] = 1; c->r[3] = 0; W32(c, stk, req); c->r[13] = stk;
        au_DataSave(c);
        RT_LOGI("savedata SELFTEST: DataSave -> %08x", c->r[0]);
        memcpy(c->r, sv, sizeof sv); c->r[13] = sp13;
    }
    RET(0);
}

/* ---------------- Net / NetCtl / Http / Ssl ---------------- */
#define NET_ERROR_ENETDOWN 0x80410132
static __thread uint32_t t_net_errno;
static void net_ErrnoLoc(GuestCtx *c) { if (!t_net_errno) t_net_errno = rt_galloc(4, 4); RET(t_net_errno); }
static void net_fail(GuestCtx *c) { RET(NET_ERROR_ENETDOWN); }
static void net_Htons(GuestCtx *c) { uint16_t v = (uint16_t)ARG(0); RET((uint16_t)((v >> 8) | (v << 8))); }
static void net_InetPton(GuestCtx *c) {
    unsigned a, b, cc, d;
    if (ARG(0) == 2 && sscanf(G2HS(ARG(1)), "%u.%u.%u.%u", &a, &b, &cc, &d) == 4) {
        W32(c, ARG(2), a | (b << 8) | (cc << 16) | (d << 24)); RET(1); return;
    }
    RET(0);
}
static void netctl_GetInfo(GuestCtx *c) { RET(0x80412108); }   /* not connected */
static void netctl_Register(GuestCtx *c) { if (ARG(2)) W32(c, ARG(2), 1); RET(0); }
static void http_fail(GuestCtx *c) { RET(0x80431082); }      /* network unavailable */

/* ---------------- Np ---------------- */
#define NP_ERROR_SIGNED_OUT 0x80550006
static void np_GetNpId(GuestCtx *c) { RET(NP_ERROR_SIGNED_OUT); }
static void np_GetServiceState(GuestCtx *c) { if (ARG(0)) W32(c, ARG(0), 1); RET(0); }   /* SIGNED_OUT */
static void np_GetContentRating(GuestCtx *c) { if (ARG(0)) W32(c, ARG(0), 0); if (ARG(1)) W32(c, ARG(1), 18); RET(0); }
static void np_fail(GuestCtx *c) { RET(NP_ERROR_SIGNED_OUT); }
static void np_CreateCtx(GuestCtx *c) { RET(1); }
static void trophy_CreateContext(GuestCtx *c) { if (ARG(0)) W32(c, ARG(0), 1); RET(0); }
static void trophy_CreateHandle(GuestCtx *c) { if (ARG(0)) W32(c, ARG(0), 1); RET(0); }
static void trophy_Unlock(GuestCtx *c) {
    RT_LOGI("TROPHY unlocked: id %d", (int)ARG(2));
    if (ARG(3)) W32(c, ARG(3), 0xFFFFFFFFu);
    RET(0);
}

/* ---------------- CommonDialog (minimal) ---------------- */
static int g_dlg_status[3];   /* 0 msg, 1 netcheck, 2 trophy setup */
static void dlg_init(GuestCtx *c, int k, const char *what) { RT_LOGI("%s (auto-finished)", what); g_dlg_status[k] = 2; RET(0); }
static void msg_Init(GuestCtx *c) {
    /* SceMsgDialogParam: ... userMsgParam @+0x24 -> {buttonType, const char *msg} ; log the text */
    RT_LOGI("sceMsgDialogInit");
    g_dlg_status[0] = 2; RET(0);
}
/* SceSaveDataDialogParam (game uses sdk layout): mode @0x50 (1 fixed, 2 list, 3 user msg, 4 system msg,
 * 5 error code, 6 progress), dispType @0x54 (1 save, 2 load), listParam* @0x5c.
 * ListParam: items* @0, num @4, focusPos @8, focusId @0xC; item = 16 bytes {slotId, ...}.
 * Result: mode @0, result @4 (0 ok, 1 cancel, 2 abort), buttonId @8, slotId @0xC, slotInfo* @0x10
 * (SlotInfo {isExist, slotParam*}). */
enum { SD_OK, SD_USER_CANCELED, SD_ABORTED };
enum { SD_NONE, SD_RUNNING, SD_FINISHED };
/* A completed subdialog leaves the main dialog running until Finish or Abort.
 * Gravity Rush polls both in f_8114fcda before it reads the result. */
enum SdPhase { SD_IDLE, SD_PENDING, SD_READY, SD_COMPLETE };
static pthread_mutex_t g_sd_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_sd_next_request;
static int32_t g_sd_startup_slot = -1;
static struct {
    uint64_t request;
    uint32_t offered;
    uint32_t mode, display, outcome, slot;
    enum SdPhase phase;
    bool exists, slot_info_pending, subclosed;
    uint8_t param[SLOTPARAM_SIZE];
} g_sd;

void rt_savedata_set_startup_slot(int32_t slot) {
    pthread_mutex_lock(&g_sd_lock);
    g_sd_startup_slot = slot;
    pthread_mutex_unlock(&g_sd_lock);
}

static void sd_close(void) {
    if (g_sd.request) {
        plat_savedata_close(g_sd.request);
        g_sd.request = 0;
    }
}

static uint64_t slot_mtime(const uint8_t *param) {
    uint16_t dt[6]; memcpy(dt, param + 0x30C, sizeof dt);
    return ((((((uint64_t)dt[0] * 13 + dt[1]) * 32 + dt[2]) * 24 + dt[3]) * 60 + dt[4]) * 60 + dt[5]);
}

static bool slot_save_info(uint32_t id, uint8_t *param, bool *exists, enum SlotReadMode mode) {
    char file[1024];
    slot_file(file, sizeof file, id);
    bool missing = false;
    FILE *f = save_open_regular(file, NULL, &missing);
    if (f) {
        *exists = fread(param, 1, SLOTPARAM_SIZE, f) == SLOTPARAM_SIZE;
        fclose(f);
        if (*exists && mode != SLOT_PICKER && memcmp(param + 0x31C, "GRSLOT2", 8) != 0)
            memset(param, 0, 4);
        return true;
    }
    if (!missing && save_entry_exists(file)) {
        *exists = false;
        return true;
    }
    bool used = false;
    *exists = sdslot_param(id, param, mode, &used);
    if (used) return true;
    payload_file(file, sizeof file, id);
    return save_entry_exists(file);
}

/* Desktop preserves the old fallback, including guest IDs outside the picker range. */
static void sd_resolve_auto(GuestCtx *c, uint32_t items, uint32_t count, uint32_t kind, uint32_t focus) {
    if (count) {
        g_sd.slot = R32(c, items);
        if (g_sd.display == 2) {
            uint64_t best = 0;
            for (uint32_t i = 0; i < count; i++) {
                uint32_t id = R32(c, items + i * 16);
                uint8_t param[SLOTPARAM_SIZE];
                if (!slot_read_param(id, param, SLOT_LEGACY)) continue;
                uint64_t key = slot_mtime(param);
                if (!g_sd.exists || key > best) {
                    best = key;
                    g_sd.slot = id;
                    g_sd.exists = true;
                    memcpy(g_sd.param, param, sizeof param);
                }
            }
            return;
        }
        if (kind != 6) focus = 0;
        for (uint32_t i = 0; i < count; i++) {
            if (R32(c, items + i * 16) == focus) { g_sd.slot = focus; break; }
        }
    }
    g_sd.exists = slot_read_param(g_sd.slot, g_sd.param, SLOT_LEGACY);
}

static int sd_begin_picker(GuestCtx *c, uint32_t items, uint32_t count, uint32_t kind, uint32_t focus) {
    PlatSaveSlot rows[SAVE_SLOT_COUNT];
    uint32_t seen = 0;
    uint32_t num = 0;
    int32_t focus_id = -1;
    bool have_newest = false;
    uint64_t newest = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t id = R32(c, items + i * 16);
        if (id >= SAVE_SLOT_COUNT || (seen & (1u << id))) continue;
        seen |= 1u << id;

        PlatSaveSlot *row = &rows[num];
        bool exists, occupied;
        if (g_sd.display == 2) {
            if (!slot_is_loadable(id, row->metadata, SLOT_PICKER)) continue;
            occupied = exists = true;
        } else {
            occupied = slot_save_info(id, row->metadata, &exists, SLOT_PICKER);
        }
        num++;
        row->id = id;
        row->occupied = occupied;
        if (!exists) memset(row->metadata, 0, sizeof row->metadata);
        g_sd.offered |= 1u << id;

        if (num == 1 || (kind == 8 && id == focus)) focus_id = id;
        if (kind == 6 && occupied) {
            uint64_t key = exists ? slot_mtime(row->metadata) : 0;
            if (!have_newest || key > newest) {
                have_newest = true;
                newest = key;
                focus_id = id;
            }
        }
    }

    uint64_t request = ++g_sd_next_request;
    int response = plat_savedata_begin(request, g_sd.display, rows, num, focus_id);
    if (response == PLAT_SAVE_PENDING) {
        g_sd.request = request;
        g_sd.phase = SD_PENDING;
    }
    return response;
}

static uint32_t sd_begin(GuestCtx *c, uint32_t items, uint32_t count, uint32_t kind, uint32_t focus,
                         int32_t startup_slot) {
    if (startup_slot >= 0) {
        for (uint32_t i = 0; i < count; i++) {
            if (R32(c, items + i * 16) != (uint32_t)startup_slot) continue;
            if (slot_is_loadable(startup_slot, g_sd.param, SLOT_STRICT)) {
                g_sd.slot = startup_slot;
                g_sd.exists = true;
                return SD_OK;
            }
            break;
        }
        RT_LOGW("savedata: startup slot %u unavailable", (uint32_t)startup_slot);
        return SD_USER_CANCELED;
    }
    int response = plat_savedata_has_picker() ? sd_begin_picker(c, items, count, kind, focus) : PLAT_SAVE_AUTO;
    if (response == PLAT_SAVE_PENDING) return SD_OK;
    if (response != PLAT_SAVE_AUTO) return SD_USER_CANCELED;
    sd_resolve_auto(c, items, count, kind, focus);
    return SD_OK;
}

static void sd_capture(GuestCtx *c, bool continued) {
    uint32_t p = ARG(0);
    if (!p) { RET(0x80100600); return; }
    pthread_mutex_lock(&g_sd_lock);
    sd_close();
    g_sd.mode = R32(c, p + 0x50);
    uint32_t display = R32(c, p + 0x54);
    if (!continued || display) g_sd.display = display;
    g_sd.phase = SD_READY;
    g_sd.offered = 0;
    g_sd.slot = 0;
    g_sd.exists = false;
    g_sd.slot_info_pending = g_sd.mode != 2;
    g_sd.subclosed = false;
    uint32_t list = g_sd.mode == 2 ? R32(c, p + 0x5c) : 0;
    uint32_t items = list ? R32(c, list) : 0;
    uint32_t count = items ? R32(c, list + 4) : 0;
    uint32_t kind = list ? R32(c, list + 8) : 0;
    uint32_t focus = list ? R32(c, list + 0xc) : 0;
    if (g_sd.mode == 2 && (g_sd.display == 1 || g_sd.display == 2)) {
        int32_t startup_slot = -1;
        if (g_sd.display == 2) {
            startup_slot = g_sd_startup_slot;
            g_sd_startup_slot = -1;
        }
        g_sd.outcome = sd_begin(c, items, count, kind, focus, startup_slot);
    } else {
        if (!g_sd.slot_info_pending) sd_resolve_auto(c, items, count, kind, focus);
        g_sd.outcome = SD_OK;
    }
    RT_LOGI("sceSaveDataDialog%s: mode %u disp %u list %08x substatus %d",
            continued ? "Continue" : "Init", g_sd.mode, g_sd.display, list,
            g_sd.phase == SD_PENDING ? SD_RUNNING : SD_FINISHED);
    pthread_mutex_unlock(&g_sd_lock);
    RET(0);
}

static void sd_Init(GuestCtx *c) { sd_capture(c, false); }
static void sd_Continue(GuestCtx *c) { sd_capture(c, true); }

static void sd_poll(void) {
    if (g_sd.phase != SD_PENDING) return;
    int confirmed = 0;
    int slot = plat_savedata_poll(g_sd.request, &confirmed);
    if (slot == PLAT_SAVE_PENDING) return;
    sd_close();
    g_sd.phase = SD_READY;
    if (slot >= 0 && slot < SAVE_SLOT_COUNT && (g_sd.offered & (1u << slot))) {
        if (g_sd.display == 2) {
            if (!slot_is_loadable(slot, g_sd.param, SLOT_STRICT)) goto cancel;
            g_sd.exists = true;
        } else {
            bool occupied = slot_save_info(slot, g_sd.param, &g_sd.exists, SLOT_STRICT);
            if (occupied && !confirmed) goto cancel;
        }
        g_sd.slot = slot;
        g_sd.outcome = SD_OK;
        return;
    }

cancel:
    g_sd.exists = false;
    g_sd.outcome = SD_USER_CANCELED;
}

static void sd_Status(GuestCtx *c) {
    pthread_mutex_lock(&g_sd_lock);
    sd_poll();
    RET(g_sd.phase == SD_IDLE ? SD_NONE : g_sd.phase == SD_COMPLETE ? SD_FINISHED : SD_RUNNING);
    pthread_mutex_unlock(&g_sd_lock);
}

static void sd_SubStatus(GuestCtx *c) {
    pthread_mutex_lock(&g_sd_lock);
    sd_poll();
    RET(g_sd.phase == SD_PENDING ? SD_RUNNING : g_sd.phase == SD_READY ? SD_FINISHED : SD_NONE);
    pthread_mutex_unlock(&g_sd_lock);
}

static void sd_Result(GuestCtx *c) {
    uint32_t r = ARG(0);
    pthread_mutex_lock(&g_sd_lock);
    sd_poll();
    if (g_sd.phase != SD_READY && g_sd.phase != SD_COMPLETE) {
        RET(0x80020410);
    } else if (!r) {
        RET(0x80100600);
    } else {
        W32(c, r, g_sd.mode);
        W32(c, r + 4, g_sd.outcome);
        W32(c, r + 8, g_sd.outcome == SD_OK && !g_sd.subclosed);
        W32(c, r + 0xc, g_sd.slot);
        uint32_t si = R32(c, r + 0x10);
        if (si) {
            if (g_sd.slot_info_pending) {
                g_sd.exists = slot_read_param(g_sd.slot, g_sd.param, SLOT_REGULAR);
                g_sd.slot_info_pending = false;
            }
            W32(c, si, g_sd.exists);
            uint32_t sp = R32(c, si + 4);
            if (sp && g_sd.exists) memcpy(G2H(sp), g_sd.param, SLOTPARAM_SIZE);
        }
        RT_LOGI("sceSaveDataDialogGetResult: mode %u -> slot %u exists %d", g_sd.mode, g_sd.slot, g_sd.exists);
        RET(0);
    }
    pthread_mutex_unlock(&g_sd_lock);
}

static void sd_Finish(GuestCtx *c) {
    if (!ARG(0)) { RET(0x80020402); return; }
    pthread_mutex_lock(&g_sd_lock);
    sd_poll();
    if (g_sd.phase == SD_READY) {
        g_sd.phase = SD_COMPLETE;
        RET(0);
    } else {
        RET(g_sd.phase == SD_PENDING ? 0x80020410 : 0x80020404);
    }
    pthread_mutex_unlock(&g_sd_lock);
}

static void sd_Abort(GuestCtx *c) {
    pthread_mutex_lock(&g_sd_lock);
    if (g_sd.phase == SD_PENDING || g_sd.phase == SD_READY) {
        sd_close();
        g_sd.phase = SD_COMPLETE;
        g_sd.outcome = SD_ABORTED;
        g_sd.slot = 0;
        g_sd.exists = false;
        g_sd.slot_info_pending = false;
    }
    pthread_mutex_unlock(&g_sd_lock);
    RET(0);
}

static void sd_SubClose(GuestCtx *c) {
    pthread_mutex_lock(&g_sd_lock);
    if (g_sd.phase == SD_PENDING) {
        sd_close();
        g_sd.phase = SD_READY;
        g_sd.outcome = SD_OK;
        g_sd.subclosed = true;    /* Programmatic close did not press a button. */
    }
    pthread_mutex_unlock(&g_sd_lock);
    RET(0);
}

static void sd_Term(GuestCtx *c) {
    pthread_mutex_lock(&g_sd_lock);
    sd_close();
    g_sd.phase = SD_IDLE;
    g_sd.display = 0;
    pthread_mutex_unlock(&g_sd_lock);
    RET(0);
}
static void nc_Init(GuestCtx *c) { dlg_init(c, 1, "sceNetCheckDialogInit"); }
static void tr_Init(GuestCtx *c) { dlg_init(c, 2, "sceNpTrophySetupDialogInit"); }
static void msg_Status(GuestCtx *c) { RET(g_dlg_status[0]); }
static void nc_Status(GuestCtx *c) { RET(g_dlg_status[1]); }
static void tr_Status(GuestCtx *c) { RET(g_dlg_status[2]); }
static void msg_Term(GuestCtx *c) { g_dlg_status[0] = 0; RET(0); }
static void nc_Term(GuestCtx *c) { g_dlg_status[1] = 0; RET(0); }
static void tr_Term(GuestCtx *c) { g_dlg_status[2] = 0; RET(0); }
static void msg_Result(GuestCtx *c) {
    /* SceMsgDialogResult {int mode; int result; int buttonId; ...} */
    if (ARG(0)) { W32(c, ARG(0) + 4, 0); W32(c, ARG(0) + 8, 1); }   /* OK / YES */
    RET(0);
}
static void nc_Result(GuestCtx *c) { if (ARG(0)) W32(c, ARG(0), 1); RET(0); }   /* USER_CANCELED */
static void tr_Result(GuestCtx *c) { if (ARG(0)) W32(c, ARG(0), 0); RET(0); }

const RtExport rt_exports_core_stubs[] = {
    E(sceSysmoduleLoadModule, sm_Load), E(sceSysmoduleUnloadModule, ret0), E(sceSysmoduleIsLoaded, sm_IsLoaded),
    E(scePowerSetConfigurationMode, ret0), E(sceKernelSetGPO, ret0),
    E(sceScreenShotSetParam, ret0), E(sceScreenShotSetOverlayImage, ret0), E(sceScreenShotEnable, ret0),
    E(sceScreenShotDisable, ret0),
    E(sceAppUtilInit, au_Init), E(sceAppUtilShutdown, ret0), E(sceAppUtilSystemParamGetInt, au_SystemParamGetInt),
    E(sceAppUtilSaveDataDataSave, au_DataSave), E(sceAppUtilSaveDataSlotGetParam, au_SlotGetParam),
    E(sceAppUtilSaveDataSlotSetParam, au_SlotSetParam), E(sceAppUtilSaveDataDataRemove, au_DataRemove),
    E(sceAppUtilDrmOpen, ret0), E(sceAppUtilDrmClose, ret0),
    /* net */
    E(sceNetInit, ret0), E(sceNetTerm, ret0), E(sceNetErrnoLoc, net_ErrnoLoc), E(sceNetHtons, net_Htons), E(sceNetNtohs, net_Htons),
    E(sceNetInetPton, net_InetPton), E(sceNetSocket, net_fail), E(sceNetSocketClose, ret0), E(sceNetBind, net_fail),
    E(sceNetListen, net_fail), E(sceNetAccept, net_fail), E(sceNetConnect, net_fail), E(sceNetSend, net_fail),
    E(sceNetRecv, net_fail), E(sceNetSetsockopt, net_fail), E(sceNetResolverCreate, net_fail), E(sceNetResolverDestroy, ret0),
    E(sceNetResolverStartNtoa, net_fail), E(sceNetEpollCreate, net_fail), E(sceNetEpollControl, net_fail),
    E(sceNetEpollWait, net_fail), E(sceNetEpollDestroy, ret0),
    E(sceNetCtlInit, ret0), E(sceNetCtlTerm, ret0), E(sceNetCtlInetGetInfo, netctl_GetInfo),
    E(sceNetCtlInetRegisterCallback, netctl_Register), E(sceNetCtlInetUnregisterCallback, ret0),
    E(sceNetCtlAdhocRegisterCallback, netctl_Register), E(sceNetCtlAdhocUnregisterCallback, ret0),
    E(sceSslInit, ret0), E(sceSslTerm, ret0),
    E(sceHttpInit, ret0), E(sceHttpTerm, ret0), E(sceHttpCreateTemplate, http_fail), E(sceHttpDeleteTemplate, ret0),
    E(sceHttpCreateConnectionWithURL, http_fail), E(sceHttpDeleteConnection, ret0), E(sceHttpCreateRequestWithURL, http_fail),
    E(sceHttpDeleteRequest, ret0), E(sceHttpSendRequest, http_fail), E(sceHttpAbortRequest, ret0), E(sceHttpReadData, http_fail),
    E(sceHttpGetStatusCode, http_fail), E(sceHttpGetResponseContentLength, http_fail), E(sceHttpGetAllResponseHeaders, http_fail),
    E(sceHttpParseResponseHeader, http_fail), E(sceHttpAddRequestHeader, ret0), E(sceHttpSetAuthEnabled, ret0),
    E(sceHttpSetAutoRedirect, ret0), E(sceHttpSetConnectTimeOut, ret0), E(sceHttpSetSendTimeOut, ret0), E(sceHttpSetRecvTimeOut, ret0),
    E(sceHttpGetLastErrno, ret0), E(sceHttpsLoadCert, ret0), E(sceHttpsUnloadCert, ret0), E(sceHttpsEnableOption, ret0),
    E(sceHttpsDisableOption, ret0), E(sceHttpsGetSslError, ret0),
    /* np */
    E(sceNpInit, ret0), E(sceNpTerm, ret0), E(sceNpCheckCallback, ret0), E(sceNpManagerGetNpId, np_GetNpId),
    E(sceNpGetServiceState, np_GetServiceState), E(sceNpManagerGetContentRatingFlag, np_GetContentRating),
    E(sceNpBasicInit, ret0), E(sceNpBasicTerm, ret0), E(sceNpBasicRegisterHandler, ret0), E(sceNpBasicUnregisterHandler, ret0),
    E(sceNpBasicCheckCallback, ret0),
    E(sceNpActivityInit, ret0), E(sceNpActivityTerm, ret0), E(sceNpActivityPostStatus, np_fail),
    E(sceNpScoreInit, ret0), E(sceNpScoreTerm, ret0), E(sceNpScoreCreateTitleCtx, np_CreateCtx), E(sceNpScoreDeleteTitleCtx, ret0),
    E(sceNpScoreCreateRequest, np_CreateCtx), E(sceNpScoreDeleteRequest, ret0), E(sceNpScoreAbortRequest, ret0),
    E(sceNpScoreGetBoardInfo, np_fail), E(sceNpScoreRecordScore, np_fail), E(sceNpScoreGetRankingByRange, np_fail),
    E(sceNpScoreGetRankingByNpId, np_fail),
    E(sceNpTrophyInit, ret0), E(sceNpTrophyTerm, ret0), E(sceNpTrophyCreateContext, trophy_CreateContext),
    E(sceNpTrophyDestroyContext, ret0), E(sceNpTrophyCreateHandle, trophy_CreateHandle), E(sceNpTrophyDestroyHandle, ret0),
    E(sceNpTrophyAbortHandle, ret0), E(sceNpTrophyUnlockTrophy, trophy_Unlock),
    /* common dialog */
    E(sceCommonDialogUpdate, ret0), E(sceCommonDialogSetConfigParam, ret0),
    E(sceMsgDialogInit, msg_Init), E(sceMsgDialogGetStatus, msg_Status), E(sceMsgDialogGetResult, msg_Result), E(sceMsgDialogTerm, msg_Term),
    E(sceSaveDataDialogInit, sd_Init), E(sceSaveDataDialogGetStatus, sd_Status), E(sceSaveDataDialogGetResult, sd_Result),
    E(sceSaveDataDialogTerm, sd_Term), E(sceSaveDataDialogAbort, sd_Abort), E(sceSaveDataDialogContinue, sd_Continue),
    E(sceSaveDataDialogFinish, sd_Finish), E(sceSaveDataDialogSubClose, sd_SubClose), E(sceSaveDataDialogGetSubStatus, sd_SubStatus),
    E(sceNetCheckDialogInit, nc_Init), E(sceNetCheckDialogGetStatus, nc_Status), E(sceNetCheckDialogGetResult, nc_Result),
    E(sceNetCheckDialogTerm, nc_Term), E(sceNetCheckDialogAbort, ret0),
    E(sceNpTrophySetupDialogInit, tr_Init), E(sceNpTrophySetupDialogGetStatus, tr_Status),
    E(sceNpTrophySetupDialogGetResult, tr_Result), E(sceNpTrophySetupDialogTerm, tr_Term),
    { 0, 0, 0 }
};
