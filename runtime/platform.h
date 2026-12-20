/* platform.h — services the runtime needs from the host app (port/desktop: Windows+SDL2,
 * port/android: NativeActivity). Plain C, no Vulkan headers needed (handles are void-pointers or uint64_t).
 * Owner: runtime core. Implementations: desktop/platform_sdl.c, android/.../platform_android.c.
 *
 * Threading: plat_pump_events() runs on the host main thread (the one that created the window).
 * Everything else may be called from any thread (guest threads, audio thread, GPU thread).
 */
#ifndef RT_PLATFORM_H
#define RT_PLATFORM_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- paths ---- */
const char *plat_app_root(void);    /* decrypted app dir (eboot.bin, Gravite.psarc, sce_sys) = app0: */
const char *plat_data_root(void);   /* writable root: <root>/save = savedata0:, <root>/ux0 = ux0: */
const char *plat_meta_dir(void);    /* where functions.json / missing_functions.txt live (may equal data root) */

/* ---- logging ---- */
void plat_log(int level, const char *line);   /* level: 0 debug,1 info,2 warn,3 error; line has no '\n' */
void plat_fatal(const char *msg);              /* show/record a fatal error (does not need to return) */

/* ---- window / Vulkan surface ---- */
/* Instance extensions the surface needs (VK_KHR_surface + platform one). Valid after plat_init. */
const char *const *plat_vk_instance_extensions(uint32_t *count);
/* Create a VkSurfaceKHR for VkInstance `instance`; writes it to *out_surface (VkSurfaceKHR*). 0 = ok. */
int  plat_vk_create_surface(void *instance, uint64_t *out_surface);
/* vkGetInstanceProcAddr of the loader the platform uses (cast to PFN_vkGetInstanceProcAddr). */
void *plat_vk_get_instance_proc_addr(void);
void plat_get_drawable_size(int *w, int *h);
int  plat_surface_generation(void);   /* increments when the surface was lost/recreated (Android) */

/* ---- input snapshot ---- */
/* Vita button bits (SceCtrl) */
enum {
    PLAT_BTN_SELECT = 0x00000001, PLAT_BTN_L3 = 0x00000002, PLAT_BTN_R3 = 0x00000004, PLAT_BTN_START = 0x00000008,
    PLAT_BTN_UP = 0x00000010, PLAT_BTN_RIGHT = 0x00000020, PLAT_BTN_DOWN = 0x00000040, PLAT_BTN_LEFT = 0x00000080,
    PLAT_BTN_L2 = 0x00000100, PLAT_BTN_R2 = 0x00000200, PLAT_BTN_L1 = 0x00000400, PLAT_BTN_R1 = 0x00000800,
    PLAT_BTN_TRIANGLE = 0x00001000, PLAT_BTN_CIRCLE = 0x00002000, PLAT_BTN_CROSS = 0x00004000, PLAT_BTN_SQUARE = 0x00008000,
    PLAT_BTN_PS = 0x00010000,
};
typedef struct PlatTouch { int id; float x, y; } PlatTouch;   /* x,y normalized 0..1 over the panel */
#define PLAT_INPUT_HAS_QUAT 1
typedef struct PlatInput {
    uint64_t timestamp_us;
    uint32_t buttons;                 /* PLAT_BTN_* */
    uint8_t  lx, ly, rx, ry;          /* 0..255, 128 = centre (Vita convention, y down) */
    int      front_count, back_count;
    PlatTouch front[8], back[4];
    float    gyro[3];                 /* rad/s, Vita device axes (x right, y up, z towards viewer) */
    float    accel[3];                /* specific force in g, screen axes (flat face-up = 0,0,+1) */
    int      has_motion;              /* 1 if gyro/accel are real sensor data (or emulated by mouse) */
    /* Optional hardware-fused orientation & sensor timestamps (zero-init safe for existing platforms) */
    float    quat[4];                 /* {x, y, z, w} screen->world from TYPE_GAME_ROTATION_VECTOR */
    int      has_quat;                /* 1 if quat[] is valid hardware-fused orientation */
    int      motion_epoch;            /* incremented by platform on display rotation change or user recenter */
    uint64_t motion_ts_us;            /* latest hardware sensor timestamp in us (0 = use wall clock) */
    /* Gravity Slide tilt steering (zero-init safe): while slide_active, runtime/input injects a roll of -slide_stick * GR_SLIDE_TILT_DEG
     * degrees (about the screen normal) into the motion state the game reads. slide_stick: -1 (left) .. +1 (right). */
    int      slide_active;
    float    slide_stick;
} PlatInput;
#define PLAT_INPUT_HAS_SLIDE 1
void plat_get_input(PlatInput *out);

/* ---- savedata list dialog (host only) ---- */
enum { PLAT_SAVE_AUTO = -3, PLAT_SAVE_PENDING = -2, PLAT_SAVE_CANCEL = -1 };
typedef struct PlatSaveSlot {
    int32_t id;
    int32_t occupied;
    uint8_t metadata[0x34c];   /* Original slot parameter bytes, or zeros if unavailable. */
} PlatSaveSlot;
/* Hosts without a picker use legacy auto-selection without building rows. */
int plat_savedata_has_picker(void);
/* begin copies rows before returning AUTO, PENDING or CANCEL. poll returns PENDING
 * until it consumes an answer: a nonnegative slot ID or CANCEL. The caller closes
 * the request after consuming the answer or abandoning it. */
int plat_savedata_begin(uint64_t request, int32_t mode, const PlatSaveSlot *slots,
                        uint32_t count, int32_t focus_id);
int plat_savedata_poll(uint64_t request, int *overwrite_confirmed);
void plat_savedata_close(uint64_t request);

/* ---- audio ---- */
/* Open one output stream (stereo s16). Call on_start before audio callbacks from
 * each new device stream, including replacements, after the previous stream is closed.
 * cb runs on the audio thread and fills `frames` frames. */
typedef void (*PlatAudioStartCb)(void *user);
typedef void (*PlatAudioCb)(void *user, int16_t *out, int frames);
int  plat_audio_open(int rate, int channels, PlatAudioStartCb on_start, PlatAudioCb cb, void *user);   /* 0 = ok */
void plat_audio_close(void);

/* ---- lifecycle ---- */
int  plat_should_quit(void);
void plat_pump_events(void);          /* host main thread only */
void plat_request_quit(void);

#ifdef __cplusplus
}
#endif
#endif
