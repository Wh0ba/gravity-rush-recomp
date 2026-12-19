#include "../rt.h"
#include "../../platform.h"

#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    DIALOG = 0x100, LIST = 0x180, ITEMS = 0x200,
    FINISH = 0x380, RESULT = 0x400, INFO = 0x420, PARAM = 0x440,
    SLOT_SIZE = 0x34C, SLOT_STRIDE = 0x400, TABLE_SIZE = 21 * SLOT_STRIDE + SLOT_SIZE,
};
static uint8_t memory[0x1000];
static GuestCtx guest = { .mem = memory };
static char root[] = "/tmp/grport-savedata-dialog-XXXXXX";
static char warning[96];
static const uint32_t load_ids[] = { 0, 7 };
static const uint8_t payload[0x102] = {
    'g', 'g', 'd', 'L', [8] = 2, [9] = 1, [0x101] = 0x5A,
};
static uint8_t old_slot[SLOT_SIZE], new_slot[SLOT_SIZE], invalid_slot[SLOT_SIZE];
static uint8_t table[TABLE_SIZE];

static struct {
    bool enabled, confirmed;
    uint64_t last_request, active;
    int reply, mode, focus;
    uint32_t count;
    PlatSaveSlot rows[20];
} picker;

int plat_savedata_has_picker(void) { return picker.enabled; }

int plat_savedata_begin(uint64_t request, int32_t mode, const PlatSaveSlot *slots,
                        uint32_t count, int32_t focus_id) {
    assert(picker.enabled && !picker.active && request > picker.last_request);
    assert(count <= sizeof picker.rows / sizeof picker.rows[0]);
    picker.last_request = request;
    picker.count = count;
    picker.mode = mode;
    picker.focus = focus_id;
    memcpy(picker.rows, slots, count * sizeof *slots);
    if (!count) return PLAT_SAVE_CANCEL;
    picker.active = request;
    picker.reply = PLAT_SAVE_PENDING;
    return PLAT_SAVE_PENDING;
}

int plat_savedata_poll(uint64_t request, int *overwrite_confirmed) {
    assert(picker.active && request == picker.active);
    int reply = picker.reply;
    if (reply == PLAT_SAVE_PENDING) return PLAT_SAVE_PENDING;
    picker.reply = PLAT_SAVE_CANCEL;
    *overwrite_confirmed = picker.confirmed;
    return reply;
}

void plat_savedata_close(uint64_t request) {
    if (request == picker.active) picker.active = 0;
}

static bool picker_reply(uint64_t request, int slot, bool confirmed) {
    if (request != picker.active || picker.reply != PLAT_SAVE_PENDING) return false;
    picker.reply = slot;
    picker.confirmed = confirmed;
    return true;
}

const char *io_data_root(void) { return root; }
uint32_t rt_galloc(uint32_t size, uint32_t align) { (void)size; (void)align; abort(); }
void rt_log(int level, const char *fmt, ...) {
    if (level != RT_LOG_WARN) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(warning, sizeof warning, fmt, ap);
    va_end(ap);
}

static uint32_t dispatch(uint32_t nid, uint32_t arg) {
    for (const RtExport *e = rt_exports_core_stubs; e->nid; e++) {
        if (e->nid != nid) continue;
        guest.r[0] = arg;
        e->fn(&guest);
        return guest.r[0];
    }
    fprintf(stderr, "missing export %08x\n", nid);
    abort();
}
#define CALL(name, arg) dispatch(NID_##name, (arg))

static void path(char out[128], const char *name) { snprintf(out, 128, "%s/%s", root, name); }

static void write_file(const char *name, const void *data, size_t size) {
    char file[128]; path(file, name);
    FILE *f = fopen(file, "wb");
    assert(f);
    assert(fwrite(data, 1, size, f) == size);
    assert(fclose(f) == 0);
}

static void expect_file(const char *name, const uint8_t *data, size_t size) {
    char file[128]; path(file, name);
    FILE *f = fopen(file, "rb");
    assert(f);
    for (size_t i = 0; i < size; i++) assert(fgetc(f) == data[i]);
    assert(fgetc(f) == EOF && !ferror(f));
    assert(fclose(f) == 0);
}

static void remove_path(const char *name) {
    char file[128]; path(file, name);
    assert(remove(file) == 0);
}

static void make_dir(const char *name) {
    char file[128]; path(file, name);
    assert(mkdir(file, 0700) == 0);
}

static void slot_metadata(uint8_t *param, const char *title, uint16_t year) {
    strcpy((char *)param + 4, title);
    param[0x30C] = (uint8_t)year;
    param[0x30D] = (uint8_t)(year >> 8);
    param[0x30E] = 2;
    param[0x310] = 9;
}

static void table_slot(unsigned id, const char *title, uint16_t year, bool used) {
    table[0x200 + id] = used;
    slot_metadata(table + (id + 1) * SLOT_STRIDE, title, year);
}

static void create_saves(void) {
    assert(mkdtemp(root));
    make_dir("save");
    make_dir("save/sce_sys");
    slot_metadata(old_slot, "Older native checkpoint", 2018);
    strcpy((char *)old_slot + 0x44, "Episode 3");
    strcpy((char *)old_slot + 0xC4, "Play Time: 01:23\nReputation: 42\nPrecious Gems: 103");
    strcpy((char *)old_slot + 0x2C4, "app0:/sysdata/icon_manual.png");
    old_slot[0x312] = 12;
    old_slot[SLOT_SIZE - 1] = 0x81;
    old_slot[0] = 1;    /* A legacy port file with no GRSLOT2 marker. */
    write_file("save/sce_sys/slot0.bin", old_slot, sizeof old_slot);
    slot_metadata(invalid_slot, "Invalid native checkpoint", 2020);
    invalid_slot[3] = 1;
    memcpy(invalid_slot + 0x31C, "GRSLOT2", 8);
    write_file("save/sce_sys/slot3.bin", invalid_slot, sizeof invalid_slot);

    memcpy(table, "SDSL", 4);
    table_slot(0, "Shadowed table checkpoint", 2017, true);
    table_slot(3, "Table must not rescue slot 3", 2021, true);
    table_slot(4, "Stale unused entry", 2024, false);
    table_slot(7, "Newer table checkpoint", 2022, true);
    uint8_t *imported = table + 8 * SLOT_STRIDE;
    imported[0] = 1;
    strcpy((char *)imported + 0x44, "Episode 7");
    strcpy((char *)imported + 0xC4, "Play Time: 04:56\nReputation: 87\nPrecious Gems: 211");
    strcpy((char *)imported + 0x2C4, "app0:/sysdata/icon_autosave.png");
    imported[0x312] = 21;
    imported[SLOT_SIZE - 1] = 0xDA;
    table[0x200 + 6] = 1;    /* Occupied even without a loadable record. */
    table_slot(20, "Auxiliary data", 2023, true);
    write_file("save/sce_sys/sdslot.dat", table, sizeof table);
    memcpy(new_slot, imported, sizeof new_slot);
    new_slot[0] = 0;
    memcpy(new_slot + 0x31C, "GRSLOT2", 8);

    const unsigned ids[] = { 0, 3, 4, 7, 20 };
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        char name[32]; snprintf(name, sizeof name, "save/data%04u.bin", ids[i]);
        write_file(name, payload, sizeof payload);
    }
}

static void set_dialog(uint32_t mode, uint32_t display, const uint32_t *ids, size_t count) {
    rt_w32(&guest, DIALOG + 0x50, mode);
    rt_w32(&guest, DIALOG + 0x54, display);
    rt_w32(&guest, DIALOG + 0x5C, LIST);
    rt_w32(&guest, LIST, ids ? ITEMS : 0);
    rt_w32(&guest, LIST + 4, count);
    rt_w32(&guest, LIST + 8, 0);
    rt_w32(&guest, LIST + 0xC, 0);
    if (ids) for (size_t i = 0; i < count; i++) rt_w32(&guest, ITEMS + 16 * i, ids[i]);
}

static void expect_result_with_button(uint32_t mode, unsigned outcome, uint32_t button,
                                      uint32_t id, const uint8_t *param) {
    memset(memory + RESULT, 0xA5, PARAM + SLOT_SIZE - RESULT);
    rt_w32(&guest, RESULT + 0x10, INFO);
    rt_w32(&guest, INFO + 4, PARAM);
    assert(CALL(sceSaveDataDialogGetResult, RESULT) == 0);
    assert(rt_r32(&guest, RESULT) == mode);
    assert(rt_r32(&guest, RESULT + 4) == outcome);
    assert(rt_r32(&guest, RESULT + 8) == button);
    assert(rt_r32(&guest, RESULT + 0xC) == id);
    assert(rt_r32(&guest, INFO) == (param != NULL));
    if (param) assert(memcmp(memory + PARAM, param, SLOT_SIZE) == 0);
    else for (size_t i = 0; i < SLOT_SIZE; i++) assert(memory[PARAM + i] == 0xA5);
}

static void expect_result(uint32_t mode, unsigned outcome, uint32_t id, const uint8_t *param) {
    expect_result_with_button(mode, outcome, !outcome, id, param);
}

static void test_non_list_deferred_slot_info(void) {
    set_dialog(4, 1, load_ids, 2);
    assert(CALL(sceSaveDataDialogInit, DIALOG) == 0);
    assert(CALL(sceSaveDataDialogGetSubStatus, 0) == 2);
    memset(memory + RESULT, 0, 0x14);
    assert(CALL(sceSaveDataDialogGetResult, RESULT) == 0);
    assert(rt_r32(&guest, RESULT + 8) == 1);

    /* A button-only result must not cache the old slot. Short legacy records
     * still count as present, even when the guest does not request their bytes. */
    uint8_t short_slot[SLOT_SIZE] = {0};
    memcpy(short_slot, new_slot, 0x44);
    write_file("save/sce_sys/slot0.bin", short_slot, 0x44);
    rt_w32(&guest, RESULT + 0x10, INFO);
    rt_w32(&guest, INFO, 0);
    rt_w32(&guest, INFO + 4, 0);
    assert(CALL(sceSaveDataDialogGetResult, RESULT) == 0);
    assert(rt_r32(&guest, INFO) == 1);

    write_file("save/sce_sys/slot0.bin", old_slot, sizeof old_slot);
    expect_result(4, 0, 0, short_slot);
}

static void test_non_list_ignores_metadata_fifos(void) {
    remove_path("save/sce_sys/slot0.bin");
    remove_path("save/sce_sys/sdslot.dat");
    set_dialog(4, 1, NULL, 0);
    const char *paths[] = { "save/sce_sys/slot0.bin", "save/sce_sys/sdslot.dat" };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        char file[128]; path(file, paths[i]);
        assert(mkfifo(file, 0600) == 0);
        alarm(5);    /* A blocking open on a FIFO with no writer must fail the test. */
        assert(CALL(sceSaveDataDialogContinue, DIALOG) == 0);
        expect_result(4, 0, 0, NULL);
        alarm(0);
        remove_path(paths[i]);
    }
    write_file("save/sce_sys/slot0.bin", old_slot, sizeof old_slot);
    write_file("save/sce_sys/sdslot.dat", table, sizeof table);
}

static void expect_auto_load(void) {
    set_dialog(2, 2, load_ids, 2);
    assert(CALL(sceSaveDataDialogContinue, DIALOG) == 0);
    memset(memory + LIST, 0, 16);    /* The guest can reuse its list descriptor after capture. */
    memset(memory + ITEMS, 0, 32);
    expect_result(2, false, 7, new_slot);
}

static void test_one_shot(void) {
    uint8_t normalized[SLOT_SIZE];
    memcpy(normalized, old_slot, sizeof normalized);
    normalized[0] = 0;
    rt_savedata_set_startup_slot(0);

    assert(CALL(sceAppUtilSaveDataSlotGetParam, 7) == 0);
    assert(CALL(sceSaveDataDialogGetStatus, 0) == 0);
    set_dialog(1, 2, load_ids, 2);    /* A fixed load must not consume the launch choice. */
    assert(CALL(sceSaveDataDialogInit, DIALOG) == 0);
    expect_result(1, false, 0, normalized);
    set_dialog(2, 1, load_ids, 2);
    rt_w32(&guest, LIST + 8, 6);
    rt_w32(&guest, LIST + 0xC, 7);
    assert(CALL(sceSaveDataDialogContinue, DIALOG) == 0);
    expect_result(2, false, 7, new_slot);
    assert(CALL(sceSaveDataDialogTerm, 0) == 0);

    const uint32_t ids[] = { 7, 0 };
    set_dialog(2, 2, ids, 2);
    assert(CALL(sceSaveDataDialogInit, DIALOG) == 0);
    assert(CALL(sceSaveDataDialogGetStatus, 0) == 1);
    assert(CALL(sceSaveDataDialogGetSubStatus, 0) == 2);
    memset(memory + LIST, 0, 16);
    memset(memory + ITEMS, 0, 32);
    expect_result(2, false, 0, normalized);
    remove_path("save/sce_sys/slot0.bin");
    remove_path("save/data0000.bin");
    expect_result(2, false, 0, normalized);
    write_file("save/sce_sys/slot0.bin", old_slot, sizeof old_slot);
    write_file("save/data0000.bin", payload, sizeof payload);
    expect_auto_load();

    rt_savedata_set_startup_slot(7);
    set_dialog(2, 2, load_ids, 2);
    assert(CALL(sceSaveDataDialogContinue, DIALOG) == 0);
    expect_result(2, false, 7, new_slot);
}

static void test_desktop_legacy_load(void) {
    const uint32_t ids[] = { 0, 20 };
    uint8_t auxiliary[SLOT_SIZE];
    memcpy(auxiliary, table + 21 * SLOT_STRIDE, sizeof auxiliary);
    memcpy(auxiliary + 0x31C, "GRSLOT2", 8);
    remove_path("save/data0020.bin");
    set_dialog(2, 2, ids, 2);
    assert(CALL(sceSaveDataDialogInit, DIALOG) == 0);
    expect_result(2, 0, 20, auxiliary);
    write_file("save/data0020.bin", payload, sizeof payload);
}

static void expect_unavailable(uint32_t id) {
    warning[0] = '\0';
    assert(CALL(sceSaveDataDialogContinue, DIALOG) == 0);
    expect_result(2, true, 0, NULL);
    char expected[96]; snprintf(expected, sizeof expected, "savedata: startup slot %u unavailable", id);
    assert(strcmp(warning, expected) == 0);
    expect_auto_load();    /* Cancellation also consumes the choice. */
}

static void reject(uint32_t id, uint32_t offered) {
    rt_savedata_set_startup_slot((int32_t)id);
    set_dialog(2, 2, &offered, 1);
    expect_unavailable(id);
}

static void test_unavailable(void) {
    reject(0, 7);    /* A valid slot absent from the guest list. */
    for (unsigned missing = 0; missing < 3; missing++) {
        rt_savedata_set_startup_slot(0);
        set_dialog(2, 2, missing == 0 ? load_ids : NULL, missing == 2);
        if (missing == 1) rt_w32(&guest, DIALOG + 0x5C, 0);
        expect_unavailable(0);    /* Empty list, null list, null items. */
    }

    rt_savedata_set_startup_slot(0);
    remove_path("save/data0000.bin");
    set_dialog(2, 2, load_ids, 2);
    expect_unavailable(0);
    write_file("save/data0000.bin", payload, sizeof payload - 1);
    reject(0, 0);    /* Valid magic, but declared size exceeds file size. */
    expect_file("save/data0000.bin", payload, sizeof payload - 1);
    remove_path("save/data0000.bin");
    make_dir("save/data0000.bin");
    reject(0, 0);
    remove_path("save/data0000.bin");
    write_file("save/data0000.bin", payload, sizeof payload);

    reject(3, 3);    /* An invalid marked native record shadows a valid table entry. */
    expect_file("save/sce_sys/slot3.bin", invalid_slot, sizeof invalid_slot);
    write_file("save/sce_sys/slot3.bin", invalid_slot, sizeof invalid_slot - 1);
    reject(3, 3);
    remove_path("save/sce_sys/slot3.bin");
    char file[128]; path(file, "save/sce_sys/slot3.bin");
    assert(symlink("missing-slot.bin", file) == 0);
    reject(3, 3);
    remove_path("save/sce_sys/slot3.bin");
    write_file("save/sce_sys/slot3.bin", invalid_slot, sizeof invalid_slot);

    reject(4, 4);    /* SDSL entry with a title and date, but no used bit. */
    reject(20, 20);  /* Shared auxiliary data is not a playable slot. */
    expect_file("save/sce_sys/sdslot.dat", table, sizeof table);
    expect_file("save/sce_sys/slot0.bin", old_slot, sizeof old_slot);
    expect_file("save/data0000.bin", payload, sizeof payload);
    expect_file("save/data0007.bin", payload, sizeof payload);
}

static void open_picker(uint32_t mode, const uint32_t *ids, size_t count, uint32_t kind, uint32_t focus) {
    set_dialog(2, mode, ids, count);
    rt_w32(&guest, LIST + 8, kind);
    rt_w32(&guest, LIST + 0xC, focus);
    assert(CALL(sceSaveDataDialogContinue, DIALOG) == 0);
}

static void submit(int slot, bool confirmed) {
    assert(picker_reply(picker.active, slot, confirmed));
    assert(CALL(sceSaveDataDialogGetStatus, 0) == 1);
    assert(CALL(sceSaveDataDialogGetSubStatus, 0) == 2);
    assert(picker.active == 0);
}

static void test_inherited_display(void) {
    uint8_t normalized[SLOT_SIZE];
    memcpy(normalized, old_slot, sizeof normalized);
    normalized[0] = 0;

    set_dialog(1, 2, NULL, 0);
    assert(CALL(sceSaveDataDialogInit, DIALOG) == 0);
    rt_savedata_set_startup_slot(0);
    uint64_t previous = picker.last_request;
    open_picker(0, load_ids, 2, 6, 0);
    assert(picker.last_request == previous);
    expect_result(2, 0, 0, normalized);

    open_picker(0, load_ids, 2, 6, 0);
    assert(picker.mode == 2 && picker.active);
    submit(7, false);
    expect_result(2, 0, 7, new_slot);

    previous = picker.last_request;
    set_dialog(2, 0, load_ids, 2);
    assert(CALL(sceSaveDataDialogInit, DIALOG) == 0);
    assert(picker.last_request == previous);
    expect_result(2, 0, 0, normalized);
}

static void test_finish_without_result(void) {
    const int answers[] = { 7, PLAT_SAVE_CANCEL };
    for (size_t i = 0; i < sizeof answers / sizeof answers[0]; i++) {
        open_picker(2, load_ids, 2, 0, 0);
        uint64_t request = picker.active;
        assert(CALL(sceSaveDataDialogFinish, FINISH) == 0x80020410);
        assert(picker_reply(request, answers[i], false));
        assert(CALL(sceSaveDataDialogFinish, FINISH) == 0);
        assert(picker.active == 0);
        assert(CALL(sceSaveDataDialogGetStatus, 0) == 2);
        assert(CALL(sceSaveDataDialogGetSubStatus, 0) == 0);
        bool canceled = answers[i] == PLAT_SAVE_CANCEL;
        expect_result(2, canceled, canceled ? 0 : 7, canceled ? NULL : new_slot);
        assert(CALL(sceSaveDataDialogTerm, 0) == 0);
        assert(CALL(sceSaveDataDialogGetStatus, 0) == 0);
    }
}

static void test_modal_load(void) {
    const uint32_t ids[] = { 3, 0, 0, 20, 7, 4 };
    uint8_t normalized[SLOT_SIZE];
    memcpy(normalized, old_slot, sizeof normalized);
    normalized[0] = 0;

    rt_savedata_set_startup_slot(0);
    uint64_t previous = picker.last_request;
    open_picker(2, ids, 6, 6, 0);
    expect_result(2, 0, 0, normalized);
    assert(picker.last_request == previous);

    open_picker(2, ids, 6, 6, 0);
    assert(picker.mode == 2 && picker.focus == 7 && picker.count == 2);
    assert(picker.rows[0].id == 0 && picker.rows[0].occupied == 1);
    assert(memcmp(picker.rows[0].metadata, old_slot, SLOT_SIZE) == 0);
    assert(picker.rows[1].id == 7 && picker.rows[1].occupied == 1);
    assert(memcmp(picker.rows[1].metadata, table + 8 * SLOT_STRIDE, SLOT_SIZE) == 0);
    assert(CALL(sceSaveDataDialogGetStatus, 0) == 1);
    assert(CALL(sceSaveDataDialogGetSubStatus, 0) == 1);
    uint8_t before[PARAM + SLOT_SIZE - RESULT];
    memset(memory + RESULT, 0xA5, sizeof before);
    rt_w32(&guest, RESULT + 0x10, INFO);
    rt_w32(&guest, INFO + 4, PARAM);
    memcpy(before, memory + RESULT, sizeof before);
    assert(CALL(sceSaveDataDialogGetResult, RESULT) == 0x80020410);
    assert(memcmp(before, memory + RESULT, sizeof before) == 0);

    memset(memory + LIST, 0, 16);
    memset(memory + ITEMS, 0, 16 * (sizeof ids / sizeof ids[0]));
    submit(0, false);
    expect_result(2, 0, 0, normalized);

    open_picker(2, ids, 6, 8, 0);
    assert(picker.focus == 0);
    remove_path("save/data0000.bin");
    submit(0, false);
    expect_result(2, 1, 0, NULL);
    write_file("save/data0000.bin", payload, sizeof payload);
    expect_result(2, 1, 0, NULL);

    open_picker(2, ids, 1, 8, 3);
    assert(picker.count == 0 && picker.focus == -1);
    expect_result(2, 1, 0, NULL);
}

static void test_modal_save(void) {
    const uint32_t ids[] = { 20, 5, 4, 0, 3, 5, 7, 6 };
    open_picker(1, ids, 8, 0, 0);
    assert(picker.mode == 1 && picker.focus == 5 && picker.count == 6);
    const int expected[] = { 5, 4, 0, 3, 7, 6 };
    const uint8_t blank[SLOT_SIZE] = {0};
    const uint8_t *expected_metadata[] = {
        blank, blank, old_slot, invalid_slot, table + 8 * SLOT_STRIDE, blank,
    };
    for (size_t i = 0; i < 6; i++) {
        assert(picker.rows[i].id == expected[i]);
        assert(picker.rows[i].occupied == (i != 0));
        assert(memcmp(picker.rows[i].metadata, expected_metadata[i], SLOT_SIZE) == 0);
    }
    submit(5, false);
    expect_result(2, 0, 5, NULL);
    char file[128]; path(file, "save/data0005.bin");
    assert(access(file, F_OK) != 0);
    assert(CALL(sceSaveDataDialogFinish, FINISH) == 0);
    assert(CALL(sceSaveDataDialogAbort, 0) == 0);
    expect_result(2, 0, 5, NULL);

    open_picker(1, ids, 8, 8, 4);
    assert(picker.focus == 4);
    submit(4, false);
    expect_result(2, 1, 0, NULL);

    open_picker(1, ids, 8, 8, 4);
    submit(4, true);
    expect_result(2, 0, 4, NULL);

    open_picker(1, ids, 8, 6, 0);
    assert(picker.focus == 7);
    submit(7, true);
    expect_result(2, 0, 7, new_slot);
    set_dialog(4, 1, ids, 8);
    uint64_t previous = picker.last_request;
    assert(CALL(sceSaveDataDialogContinue, DIALOG) == 0);
    assert(picker.last_request == previous);
    assert(CALL(sceSaveDataDialogGetSubStatus, 0) == 2);
    memset(memory + RESULT, 0, 0x14);
    assert(CALL(sceSaveDataDialogGetResult, RESULT) == 0);
    assert(rt_r32(&guest, RESULT + 8) == 1);    /* Guest follow-up confirmation is YES. */

    open_picker(1, ids, 8, 8, 5);
    assert(!picker.rows[0].occupied);
    write_file("save/data0005.bin", payload, sizeof payload);
    submit(5, false);
    expect_result(2, 1, 0, NULL);
    expect_file("save/data0005.bin", payload, sizeof payload);
    remove_path("save/data0005.bin");

    open_picker(1, ids, 8, 8, 5);
    submit(8, true);
    expect_result(2, 1, 0, NULL);
}

static void test_subclose_pending_picker(void) {
    open_picker(2, load_ids, 2, 0, 0);
    uint64_t stale = picker.active;
    assert(CALL(sceSaveDataDialogGetSubStatus, 0) == 1);
    assert(picker_reply(stale, 7, false));    /* Close wins before the reply is polled. */
    assert(CALL(sceSaveDataDialogSubClose, 0) == 0);
    assert(picker.active == 0);
    assert(CALL(sceSaveDataDialogGetSubStatus, 0) == 2);
    assert(CALL(sceSaveDataDialogGetStatus, 0) == 1);
    expect_result_with_button(2, 0, 0, 0, NULL);

    open_picker(2, load_ids, 2, 0, 0);
    assert(!picker_reply(stale, 0, false));
    submit(7, false);
    expect_result(2, 0, 7, new_slot);
}

static void test_subclose_preserves_finished_selection(void) {
    open_picker(2, load_ids, 2, 0, 0);
    submit(7, false);
    assert(CALL(sceSaveDataDialogSubClose, 0) == 0);
    expect_result(2, 0, 7, new_slot);
}

static void test_modal_close(void) {
    open_picker(2, load_ids, 2, 0, 0);
    submit(PLAT_SAVE_CANCEL, false);
    expect_result(2, 1, 0, NULL);
    assert(picker.active == 0);

    open_picker(2, load_ids, 2, 0, 0);
    uint64_t stale = picker.active;
    assert(CALL(sceSaveDataDialogAbort, 0) == 0);
    assert(CALL(sceSaveDataDialogGetStatus, 0) == 2);
    assert(CALL(sceSaveDataDialogGetSubStatus, 0) == 0);
    expect_result(2, 2, 0, NULL);
    open_picker(2, load_ids, 2, 0, 0);
    assert(!picker_reply(stale, 0, false));
    assert(CALL(sceSaveDataDialogGetStatus, 0) == 1);
    submit(7, false);
    assert(CALL(sceSaveDataDialogAbort, 0) == 0);
    expect_result(2, 2, 0, NULL);

    open_picker(2, load_ids, 2, 0, 0);
    assert(picker_reply(picker.active, 0, false));
    open_picker(2, load_ids, 2, 0, 0);
    assert(CALL(sceSaveDataDialogGetStatus, 0) == 1);
    stale = picker.active;
    assert(CALL(sceSaveDataDialogTerm, 0) == 0);
    assert(CALL(sceSaveDataDialogGetStatus, 0) == 0);
    assert(!picker_reply(stale, 0, false));
    expect_file("save/data0000.bin", payload, sizeof payload);
    expect_file("save/data0004.bin", payload, sizeof payload);
    expect_file("save/data0007.bin", payload, sizeof payload);
    expect_file("save/sce_sys/slot0.bin", old_slot, sizeof old_slot);
    expect_file("save/sce_sys/sdslot.dat", table, sizeof table);
}

int main(void) {
    create_saves();
    test_one_shot();
    test_desktop_legacy_load();
    test_unavailable();
    test_non_list_deferred_slot_info();
    test_non_list_ignores_metadata_fifos();
    picker.enabled = true;
    test_inherited_display();
    test_finish_without_result();
    test_modal_load();
    test_modal_save();
    test_subclose_pending_picker();
    test_subclose_preserves_finished_selection();
    test_modal_close();
    const char *paths[] = {
        "save/data0000.bin", "save/data0003.bin", "save/data0004.bin",
        "save/data0007.bin", "save/data0020.bin", "save/sce_sys/slot0.bin",
        "save/sce_sys/slot3.bin", "save/sce_sys/sdslot.dat", "save/sce_sys", "save", "",
    };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) remove_path(paths[i]);
    puts("savedata dialog tests passed");
    return 0;
}
