#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "jolion_render.h"

/*
 * libjolion_menu V1.0 (20250327JL1 - 2024 GWM Haval Jolion Pro (AU), 1920x720; ported from the Lexus RX350 profile)
 *   - Dynamic Multi-Device Modern Minimalist Haval Selection Menu (1920x720 @ 30fps)
 *   - Configurable Operating Modes (/usr/data/dongle_config.txt):
 *       * menu    : Dual-protocol multi-device menu with optional 5–30s boot auto-connect
 *       * cp_only : Dedicated CarPlay Launch Screen + strict CarPlay-only protocol isolation
 *       * aa_only : Direct native Android Auto (no menu UI, watchdog disabled)
 *   - Unified MRU device sorting (CarPlay & Android Auto combined, "+ Connect Other Device" last)
 *   - Dual Input Support:
 *       1. Direct 12.3-inch Touchscreen (hidType 4, 0..1920 x 0..720): tap to connect/cancel,
 *          1.0s long-press to confirm delete, tap Haval emblem to return to Haval OEM UI
 *       2. Center Console Remote Touch Touchpad (hidType 5) & D-Pad/Knob (hidType 1):
 *          swipe/step with wrap-around, tap/click to activate, 1.2s click-hold to delete,
 *          Back/Home to cancel or return to Haval OEM UI
 *   - Live Device Name Sync: AirPlayReceiverSessionStart clientName hook + BT name refresh
 *   - special_count=1 style H.264 stream (AVCC SPS/PPS sent once at start; see TODO(car-tune) in custom_sr_thread)
 *   - Active Targeted Bluetooth MAC Reconnect (via libjolion_name.so -> sdsdk do_connect_device)
 *   - Smart AA Disconnect Auto-Return Watchdog (12s/20s grace, 60s cold boot timeout)
 */

#define ASSETS_PATH     "/usr/data/lib/jolion_assets.bin"
#define FONT_PATH       "/usr/data/lib/jolion_font.bin"
#define DEVICES_DB_PATH "/usr/data/jolion_devices.txt"
#define CONFIG_PATH     "/usr/data/dongle_config.txt"
#define LOG_PATH        "/tmp/jolion_menu.log"
#define LOG_ROTATE_PATH "/tmp/jolion_menu.log.1"
#define LOG_MAX_BYTES   65536
#define NEXT_AA_FLAG    "/usr/data/.next_boot_aa"
#define LINK_TYPE_PROP  "/usr/data/property/persist.sys.link.type"
#define TARGET_MAC_PATH "/tmp/.jolion_target_mac"
#define BT_IDLE_FLAG    "/tmp/.jolion_bt_idle"

/* Tmpfs IPC files for AA Watchdog across sdDongle parent/child fork() restarts */
#define AA_WD_LIVE      "/tmp/.aa_wd_live"
#define AA_WD_DISC      "/tmp/.aa_wd_disc"
#define AA_WD_EVER_DISC "/tmp/.aa_wd_ever_disc"
#define AA_WD_BT_RECONN "/tmp/.aa_wd_bt_reconn"
/* /tmp is lost on every reboot; the previous boots' menu logs are kept here so "Export diagnostic logs" includes them */
#define PREV_LOG_1      "/usr/data/log/jolion_menu_prev1.log"
#define PREV_LOG_2      "/usr/data/log/jolion_menu_prev2.log"
#define PREV_LOG_MAX    24576
/* One-shot: the menu boot that follows the end of an Android Auto session must not auto-connect straight back to it */
#define NO_AUTOCONN_FLAG "/usr/data/.jolion_no_autoconn"
#define PROC_DIR        "/proc"

/*
 * Hook targets for AX1800M protocol pack 202503272203CA.
 *
 * Unlike the monolithic 202610081657 pack (one non-PIE sdDongle with absolute addresses), this
 * pack splits sdDongle into shared libraries (libSdCarplay.so / libAirPlay.so / libCoreUtils.so),
 * so their load addresses are only known at run time. Everything exported is resolved with
 * dlsym(); the few non-exported objects are addressed as <libSdCarplay.so load base> + the file
 * offset below. See OFFSETS_JOLION.md for the disassembly proof of every value.
 */
#define SD_EXE_FAKE_AUTO_EXIT_LO    0x0040593cu /* sdDongle FakeAutoImpl::stopAutoExtProcesss() [LO,HI) */
#define SD_EXE_FAKE_AUTO_EXIT_HI    0x00405a6cu
#define SD_EXE_GET_SCREEN_MODE      0x004062e0u /* fallback only; normally dlsym'd (exported by sdDongle) */

/* libSdCarplay.so file offsets (anchor: exported cmdHidMsgProcExt @ 0x44d98) */
#define SDCP_OFF_CMD_HID_PROC_EXT   0x00044d98u /* cmdHidMsgProcExt(CFDictionaryRef, char *) */
#define SDCP_OFF_CFSTR_UUID         0x00063e74u /* CFSTR("uuid") */
#define SDCP_OFF_CFSTR_HID_REPORT   0x00064170u /* CFSTR("hidReport") */
#define SDCP_OFF_IS_SCALE_Y         0x0007ddecu /* int32_t[3]  (.bss) */
#define SDCP_OFF_IS_SCALE_X         0x0007ddf8u /* int32_t[3]  (.bss) */
#define SDCP_OFF_TOUCH_H_ARR        0x0007de04u /* int16_t[3]  (.bss) */
#define SDCP_OFF_TOUCH_W_ARR        0x0007de14u /* int16_t[3]  (.bss) */
#define SDCP_OFF_TS_UUID_ARR        0x0007de24u /* void*[3] CFStringRef (.bss) */
#define SDCP_OFF_TS_TYPE_ARR        0x0007de30u /* int32_t[3]  (.bss) */

/* Resolved once in jolion_menu_init() by sd_resolve_addresses(); any failure -> FAIL-OPEN to factory UI */
typedef struct {
    uintptr_t cmd_hid_proc_ext, cf_dict_get_val, cf_dict_get_data, cf_str_cmp, cf_str_get_cstr;
    uintptr_t cfstr_uuid, cfstr_hid_report;
    uintptr_t is_scale_y, is_scale_x, touch_h_arr, touch_w_arr, ts_uuid_arr, ts_type_arr;
    uintptr_t get_screen_mode, borrow_flag, borrow_ref, request_ui, ap_session_start;
} SdAddrs;
static SdAddrs g_sd;

#define ADDR_SD_FAKE_AUTO_EXIT_LO   SD_EXE_FAKE_AUTO_EXIT_LO
#define ADDR_SD_FAKE_AUTO_EXIT_HI   SD_EXE_FAKE_AUTO_EXIT_HI
#define ADDR_SD_CMD_HID_PROC_EXT    g_sd.cmd_hid_proc_ext
#define ADDR_SD_CF_DICT_GET_VAL     g_sd.cf_dict_get_val
#define ADDR_SD_CF_DICT_GET_DATA    g_sd.cf_dict_get_data
#define ADDR_SD_CF_STR_CMP          g_sd.cf_str_cmp
#define ADDR_SD_CF_STR_GET_CSTR     g_sd.cf_str_get_cstr
#define ADDR_SD_CFSTR_UUID          g_sd.cfstr_uuid
#define ADDR_SD_CFSTR_HID_REPORT    g_sd.cfstr_hid_report
#define ADDR_SD_IS_SCALE_Y          g_sd.is_scale_y
#define ADDR_SD_IS_SCALE_X          g_sd.is_scale_x
#define ADDR_SD_TOUCH_H_ARR         g_sd.touch_h_arr
#define ADDR_SD_TOUCH_W_ARR         g_sd.touch_w_arr
#define ADDR_SD_TS_UUID_ARR         g_sd.ts_uuid_arr
#define ADDR_SD_TS_TYPE_ARR         g_sd.ts_type_arr
#define ADDR_SD_GET_SCREEN_MODE     g_sd.get_screen_mode /* getScreenModeFromInitMode(AirPlayModeChanges *) */
#define ADDR_SD_BORROW_FLAG         g_sd.borrow_flag     /* screen_borrow_front_flag */
#define ADDR_SD_BORROW_REF          g_sd.borrow_ref      /* screen_borrow_count_ref */
#define ADDR_SD_REQUEST_UI          g_sd.request_ui      /* void AirplayClientSendCmdRequestUI(void) */
#define ADDR_SD_AP_SESSION_START    g_sd.ap_session_start /* OSStatus AirPlayReceiverSessionStart(session, startInfo) */

/* First 4 instructions of each hooked function (verified; install is skipped on any mismatch) */
#define EXPECTED_SD_HID0            0x3c1c0004u /* lui gp, 0x4 */
#define EXPECTED_SD_HID1            0x279cf338u /* addiu gp, gp, -0xcc8 */
#define EXPECTED_SD_HID2            0x0399e021u /* addu gp, gp, t9 */
#define EXPECTED_SD_HID3            0x27bdff80u /* addiu sp, sp, -128 */
#define EXPECTED_SD_GSM0            0x8c830000u /* lw v1, 0(a0) */
#define EXPECTED_SD_GSM1            0x24020001u /* li v0, 1 */
#define EXPECTED_SD_GSM2            0x14620007u /* bne v1, v0, +0x28 */
#define EXPECTED_SD_GSM3            0x24050003u /* li a1, 3 */
#define EXPECTED_SD_AP0             0x3c1c0003u /* lui gp, 0x3 */
#define EXPECTED_SD_AP1             0x279c5080u /* addiu gp, gp, 0x5080 */
#define EXPECTED_SD_AP2             0x0399e021u /* addu gp, gp, t9 */
#define EXPECTED_SD_AP3             0x8f998174u /* lw t9, -0x7e8c(gp) */

/* Return offsets inside libSdCommon.so (202503272203CA) BtServicePrivate::msgProc after prop_set_int("persist.sys.link.type", ...) */
#define LIBSD_OFF_REJECT_LINK_SET   0x0000c918u /* shared tail: jalr at 0xc910 (carplay<->auto mismatch rejects, val 0/1) */
#define LIBSD_OFF_SWITCH_AA_SET     0x0000d094u /* jalr at 0xd08c: Android connected in CarPlay mode -> switch AA (val 1) */

/* libsdvenc.so: h264_soft_new_video_encoder_handle + 0x1b8 loads &"high" for x264_param_apply_profile */
#define VENC_PROFILE_INSN_OFF       0x1b8u
#define VENC_PROFILE_HIGH_INSN      0x24a57f94u /* addiu a1, a1, 0x7f94 ("high")     */
#define VENC_PROFILE_BASELINE_INSN  0x24a57f80u /* addiu a1, a1, 0x7f80 ("baseline") */

/* Function pointer typedefs */
typedef void (*ScreenCallbackFn)(void *cb, const uint8_t *data, int len, int is_sps_pps);
typedef const void *(*CFDictGetValFn)(const void *dict, const void *key);
typedef const uint8_t *(*CFDictGetDataFn)(const void *dict, const void *key, void *buf, size_t max_len, size_t *out_len, int *out_err);
typedef int  (*CFStrCmpFn)(const void *s1, const void *s2, int opts);
typedef int  (*CFStrGetCStrFn)(const void *s, char *buf, long buf_sz, uint32_t enc);
typedef int  (*OrigCmdHidFn)(void *dict, char *out_flag);
typedef int  (*OrigApStartFn)(void *inSession, const void *inStartInfo);
typedef void (*RequestUIFn)(void);
typedef int  (*SendCmdFn)(const char *cmd);
typedef int  (*PropGetStrFn)(const char *key, char *val);
typedef int  (*PropSetIntFn)(const char *key, int val);
typedef int  (*SwitchBoardFn)(int board, int mode);
typedef void (*BtMsgProcFn)(void *self, const char *msg);

/* libsdvenc.so (x264) dynamic symbols */
typedef void *(*VencNewFn)(int in_w, int in_h, int out_w, int out_h);
typedef void  (*VencDestroyFn)(void *ctx);
typedef int   (*X264EncodeFn)(void *h, void **pp_nal, int *pi_nal, void *pic_in, void *pic_out);

enum MenuState {
    ST_IDLE           = 0, /* Manual wait: BT gated (AT#P0), no spinner */
    ST_CONNECTING_DEV = 1, /* Actively connecting a chosen device (or fallback CP/AA) */
    ST_PAIRING        = 2, /* "+ Connect Other Device": BT open, accepts any new iPhone or Android */
    ST_DELETE_CONFIRM = 3  /* Inline 5s destructive confirm ("Tap to Remove") after long hold */
};

enum TargetProto {
    PROTO_ANY = 0,
    PROTO_CP  = 1,
    PROTO_AA  = 2
};

enum OpMode {
    MODE_MENU    = 0, /* Dual-protocol multi-device menu (default) */
    MODE_CP_ONLY = 1, /* Dedicated CarPlay-only launch screen */
    MODE_AA_ONLY = 2  /* Direct native Android Auto (no menu UI) */
};

typedef struct {
    char     mac[16];  /* 12 uppercase hex chars */
    int      proto;    /* PROTO_CP or PROTO_AA */
    uint32_t last_used;
    char     name[96]; /* cleaned UTF-8 display name */
} SavedDevice;

#define MAX_SAVED_DEVS 8
#define MAX_MENU_ROWS  4

static int g_active  = 0; /* 1 when sdDongle is in CarPlay menu/cp_only mode (link_type==0) */
static int g_aa_mode = 0; /* 1 when sdDongle is in live AA mode (link_type==1) */
static int g_op_mode = MODE_MENU;
static int g_ap_name_sync = 0; /* config ap_name_sync=1: opt-in live iOS name sync (inStartInfo layout unverified) */
static int g_autoconn_delay_s = 0; /* 0 (off), 5, 10, 15, 20, 30 */
static volatile int g_menu_failed = 0; /* H1 fix: runtime encoder fail-open without mutating g_active */
#define MENU_LIVE() (g_active && !g_menu_failed)
static OrigCmdHidFn  g_orig_cmd_hid = NULL;
static OrigApStartFn g_orig_ap_start = NULL;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_db_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_sr_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cv;
static int g_cv_inited = 0;

static MenuRow g_rows[MAX_MENU_ROWS];
static int     g_row_count = 0;

static volatile int      g_state = ST_IDLE;
static volatile int      g_selected = 0;
static volatile int      g_pressed = 0;
static volatile int      g_oem_pressed = 0;
static int64_t           g_press_down_ms = 0;
static int               g_press_hold_threshold_ms = 1200;
static volatile int      g_long_press_fired = 0;
static volatile int      g_delete_row = -1;
static char              g_delete_mac[16] = {0};
static int64_t           g_delete_until_ms = 0;
static volatile int      g_active_row = -1;
static volatile int      g_timeout_row = -1;
static int64_t           g_timeout_until_ms = 0;
static volatile int      g_dirty = 1;
static volatile int      g_bt_gate_sent = 0;
static volatile int      g_bt_opened = 0;
static volatile int      g_screen_running = 0;
static volatile int      g_live_session_started = 0;
static int               g_commit_worker_count = 0; /* M5 fix: refcount under g_mu */
static volatile int      g_initial_force_done = 0;
static volatile int      g_kick_idle_busy = 0;
static volatile int      g_kick_wrong_busy = 0;
static volatile uint32_t g_commit_gen = 0;
static volatile uint32_t g_rows_version = 1;
static uint32_t          g_cache_rows_version = 1;
static int64_t           g_last_flip_ms = 0;
static int64_t           g_boot_init_ms = 0;

/* Cached saved Android Auto MACs (updated on reload_menu_rows_safe, guarded by g_mu) */
static char              g_aa_macs[MAX_SAVED_DEVS][16];
static int               g_aa_mac_count = 0;

/* Initial-boot auto-connect countdown state (guarded by g_mu) */
static int               g_boot_autoconn_done = 0;
static int               g_autoconn_armed = 0;
static int64_t           g_autoconn_start_ms = 0;
static volatile int      g_cp_only_single_card = 0; /* 1 only in cp_only when 0 saved iPhones exist */

/* Input tracking state (guarded by HID thread single-caller) */
static int      g_prev_knob_select = 0;
static int      g_prev_knob_back = 0;
static int      g_prev_knob_home = 0;
static int      g_ts_down = 0;
static int      g_ts_target = RX_HIT_NONE;

/* Remote Touch Indirect Touchpad tracking */
static int      g_tp_touching = 0;
static int      g_tp_click_down = 0;
static int      g_tp_anchor_x = 0;
static int      g_tp_anchor_y = 0;
static int      g_tp_start_x = 0;
static int      g_tp_start_y = 0;
static int      g_tp_swiped = 0;
static int64_t  g_tp_down_ms = 0;
static int      g_hid_diag_logged = 0;

static char g_target_mac[16] = {0};
static char g_pairing_accepted_mac[16] = {0}; /* H1 fix: exempt mid-pairing phone from displayed-device filter */
static volatile int g_target_proto = PROTO_ANY;

/* Live BT connection state captured via BtServicePrivate::msgProc */
static char g_cur_bt_mac[16]  = {0};
static char g_cur_bt_name[96] = {0};
static int  g_cur_bt_proto    = PROTO_ANY;
static char g_last_saved_mac[16]  = {0};
static char g_last_saved_name[96] = {0};
static int  g_last_saved_proto    = PROTO_ANY;
static volatile int g_block_cur_bt = 0;

static SendCmdFn     g_real_send_cmd     = NULL;
static PropGetStrFn  g_real_prop_get_str = NULL;
static PropSetIntFn  g_real_prop_set_int = NULL;
static SwitchBoardFn g_real_switch_board = NULL;
static BtMsgProcFn   g_real_bt_msg_proc  = NULL;

/* On-device 800x480 renderer + libsdvenc encoder + lazy H.264 IDR cache */
static RxResources   g_res;
static int           g_res_loaded = 0;
static uint8_t      *g_canvas = NULL;

static void         *g_venc_dl = NULL;
static VencNewFn     g_venc_new = NULL;
static VencDestroyFn g_venc_destroy = NULL;
static X264EncodeFn  g_x264_encode = NULL;
static void         *g_venc_ctx = NULL;
static uint8_t      *g_sps_pps = NULL;
static int           g_sps_pps_len = 0;
static int64_t       g_last_encode_ms = 0;

typedef struct {
    uint32_t key;
    uint8_t *data;
    int      len;
} CachedFrame;

/* A new frame costs ~0.8 s on the device, so the likely next frames are encoded ahead of time (see prewarm_next_frame).
 * Measured frames are ~12.5 KB: 32 entries stay around 400 KB. */
#define FRAME_CACHE_CAP 32
#define FRAME_PREWARM_MAX 26
static CachedFrame g_cache[FRAME_CACHE_CAP];
static int         g_cache_count = 0;
static int         g_cache_next_evict = 0;
static CachedFrame g_countdown_frame = {0, NULL, 0};

/* Background under the spinner of the frame currently held in g_canvas and the encoder's input picture, so the next
 * animation step redraws and converts only this box. Only the render thread touches it. */
#define SPIN_BOX 48
static struct {
    int      valid;
    uint32_t sig;  /* frame key without the spinner phase */
    int      x, y; /* even top-left corner */
    uint8_t  bg[SPIN_BOX * SPIN_BOX * 4];
} g_spin;

static int64_t  g_commit_ms = 0;      /* when the current connect/pairing was started by a tap */
static int      g_aa_switch_on = 0;   /* Android Auto hand-off in progress for g_aa_switch_gen */
static uint32_t g_aa_switch_gen = 0;

static uint8_t *g_tx_buf = NULL;
static size_t   g_tx_cap = 0;

/* ==================== Utilities & Logging ==================== */

static int64_t now_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

/* No lock here: stock forks a child per session while other threads log, and a child that inherits a locked mutex would
 * hang on its first line. One O_APPEND write per line keeps lines whole across threads and processes. */
static void mlog(const char *fmt, ...) {
    char line[640];
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int n = snprintf(line, sizeof(line), "[%ld.%03ld] ", (long)ts.tv_sec, ts.tv_nsec / 1000000L);
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof(line) - (size_t)n - 1, fmt, ap);
    va_end(ap);
    if (m < 0) return;
    n += m;
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    line[n++] = '\n';

    struct stat st;
    if (stat(LOG_PATH, &st) == 0 && st.st_size >= LOG_MAX_BYTES) {
        rename(LOG_PATH, LOG_ROTATE_PATH);
    }
    int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        ssize_t w = write(fd, line, (size_t)n);
        (void)w;
        close(fd);
    }
}

static void ensure_cond_monotonic(void) {
    if (g_cv_inited) return;
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&g_cv, &attr);
    pthread_condattr_destroy(&attr);
    g_cv_inited = 1;
}

static int read_link_type_file(void) {
    FILE *f = fopen(LINK_TYPE_PROP, "r");
    if (!f) return 0;
    char buf[16] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    if (n == 0) return 0;
    return atoi(buf);
}

static void send_bt_raw(const char *cmd) {
    if (!g_real_send_cmd) {
        g_real_send_cmd = (SendCmdFn)dlsym(RTLD_NEXT, "_Z12send_commandPKc");
    }
    if (g_real_send_cmd && cmd) {
        g_real_send_cmd(cmd);
    }
}

static void set_bt_idle_flag(int idle) {
    if (idle) {
        int fd = open(BT_IDLE_FLAG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
    } else {
        unlink(BT_IDLE_FLAG);
    }
}

static int spawn_detached_small(void *(*fn)(void *), void *arg) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 128 * 1024);
    pthread_t th;
    int rc = pthread_create(&th, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    return rc;
}

static void write_target_mac_file(const char *mac) {
    if (!mac || strlen(mac) != 12) {
        unlink(TARGET_MAC_PATH);
        return;
    }
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", TARGET_MAC_PATH, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%s\n", mac);
    fclose(f);
    rename(tmp, TARGET_MAC_PATH);
}

static int normalize_mac12(const char *src, char out13[13]) {
    if (!src) return 0;
    int j = 0;
    for (int i = 0; src[i] && j < 12; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == ':' || c == '-' || c == ' ') continue;
        if (isxdigit(c)) {
            out13[j++] = (char)toupper(c);
        } else {
            break;
        }
    }
    if (j != 12) return 0;
    out13[12] = '\0';
    return 1;
}

static void request_oem_ui(const char *reason) {
    mlog("OEM_RETURN: requesting Haval OEM UI (%s)", reason);
    g_initial_force_done = 1;
    if (!ADDR_SD_REQUEST_UI) return;
    RequestUIFn fn = (RequestUIFn)ADDR_SD_REQUEST_UI;
    fn();
}

static void load_dongle_config(void) {
    int mode = MODE_MENU;
    int delay = 0;
    FILE *f = fopen(CONFIG_PATH, "r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof(line), f)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
            if (strncmp(line, "mode=", 5) == 0) {
                const char *v = line + 5;
                if (strcmp(v, "cp_only") == 0) mode = MODE_CP_ONLY;
                else if (strcmp(v, "aa_only") == 0) mode = MODE_AA_ONLY;
                else mode = MODE_MENU;
            } else if (strncmp(line, "ap_name_sync=", 13) == 0) {
                g_ap_name_sync = (atoi(line + 13) == 1);
            } else if (strncmp(line, "autoconn_delay=", 15) == 0) {
                int d = atoi(line + 15);
                if (d == 0 || d == 5 || d == 10 || d == 15 || d == 20 || d == 30) {
                    delay = d;
                }
            }
        }
        fclose(f);
    }
    g_op_mode = mode;
    g_autoconn_delay_s = delay;
}

static const char *op_mode_name(int mode) {
    if (mode == MODE_CP_ONLY) return "cp_only";
    if (mode == MODE_AA_ONLY) return "aa_only";
    return "menu";
}

/* ==================== Saved Device Database ==================== */

static int load_saved_devices_locked(SavedDevice devs[MAX_SAVED_DEVS]) {
    int count = 0;
    FILE *f = fopen(DEVICES_DB_PATH, "r");
    if (!f) return 0;

    char line[256];
    while (count < MAX_SAVED_DEVS && fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (len < 16) continue;

        char *p1 = strchr(line, '|');
        if (!p1) continue;
        *p1++ = '\0';
        char *p2 = strchr(p1, '|');
        if (!p2) continue;
        *p2++ = '\0';
        char *p3 = strchr(p2, '|');
        if (!p3) continue;
        *p3++ = '\0';

        char mac12[13];
        if (!normalize_mac12(line, mac12)) continue;
        int proto = (strcmp(p1, "cp") == 0) ? PROTO_CP : ((strcmp(p1, "aa") == 0) ? PROTO_AA : PROTO_ANY);
        if (proto == PROTO_ANY) continue;

        int dup = 0;
        for (int i = 0; i < count; i++) {
            if (strcmp(devs[i].mac, mac12) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        SavedDevice *d = &devs[count++];
        memset(d, 0, sizeof(*d));
        strcpy(d->mac, mac12);
        d->proto = proto;
        d->last_used = (uint32_t)strtoul(p2, NULL, 10);
        rx_clean_device_name(p3, d->name, sizeof(d->name));
        if (d->name[0] == '\0') {
            strcpy(d->name, proto == PROTO_CP ? "iPhone" : "Android");
        }
    }
    fclose(f);
    return count;
}

static int compare_devices_mru(const void *a, const void *b) {
    const SavedDevice *da = (const SavedDevice *)a;
    const SavedDevice *db = (const SavedDevice *)b;
    if (db->last_used > da->last_used) return 1;
    if (db->last_used < da->last_used) return -1;
    return 0;
}

static int is_generic_bt_placeholder(const char *name) {
    if (!name || !name[0]) return 1;
    return (strcasecmp(name, "iPhone") == 0 || strcasecmp(name, "Android") == 0);
}

static void upsert_saved_device_ex(const char *mac_in, int proto, const char *raw_name, int is_authoritative) {
    char mac12[13];
    if (!normalize_mac12(mac_in, mac12)) return;
    if (proto != PROTO_CP && proto != PROTO_AA) return;

    char clean_name[96];
    clean_name[0] = '\0';
    if (raw_name && raw_name[0]) {
        rx_clean_device_name(raw_name, clean_name, sizeof(clean_name));
    }

    pthread_mutex_lock(&g_db_mu);
    SavedDevice devs[MAX_SAVED_DEVS];
    int count = load_saved_devices_locked(devs);

    uint32_t max_seq = 0;
    int found = -1;
    for (int i = 0; i < count; i++) {
        if (devs[i].last_used > max_seq) max_seq = devs[i].last_used;
        if (strcmp(devs[i].mac, mac12) == 0) found = i;
    }

    if (found >= 0) {
        devs[found].proto = proto;
        devs[found].last_used = max_seq + 1;
        if (clean_name[0]) {
            /* Do not let generic BT Classic "iPhone" downgrade a specific live CarPlay name */
            int block_downgrade = (!is_authoritative &&
                                   proto == PROTO_CP &&
                                   is_generic_bt_placeholder(clean_name) &&
                                   !is_generic_bt_placeholder(devs[found].name));
            if (!block_downgrade) {
                snprintf(devs[found].name, sizeof(devs[found].name), "%s", clean_name);
            }
        }
    } else {
        int slot = count;
        if (slot >= MAX_SAVED_DEVS) {
            slot = 0;
            for (int i = 1; i < count; i++) {
                if (devs[i].last_used < devs[slot].last_used) slot = i;
            }
        } else {
            count++;
        }
        memset(&devs[slot], 0, sizeof(devs[slot]));
        strcpy(devs[slot].mac, mac12);
        devs[slot].proto = proto;
        devs[slot].last_used = max_seq + 1;
        if (clean_name[0]) {
            snprintf(devs[slot].name, sizeof(devs[slot].name), "%s", clean_name);
        } else {
            strcpy(devs[slot].name, proto == PROTO_CP ? "iPhone" : "Android");
        }
    }

    qsort(devs, (size_t)count, sizeof(SavedDevice), compare_devices_mru);

    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", DEVICES_DB_PATH, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (f) {
        int io_ok = 1;
        for (int i = 0; i < count; i++) {
            if (fprintf(f, "%s|%s|%u|%s\n",
                        devs[i].mac,
                        devs[i].proto == PROTO_CP ? "cp" : "aa",
                        devs[i].last_used,
                        devs[i].name) < 0) {
                io_ok = 0;
                break;
            }
        }
        if (io_ok && (fflush(f) != 0 || fsync(fileno(f)) != 0)) io_ok = 0;
        if (fclose(f) != 0) io_ok = 0;
        if (io_ok) {
            rename(tmp, DEVICES_DB_PATH);
            mlog("DB: saved device %s (%s) [%s] (auth=%d)", mac12, proto == PROTO_CP ? "cp" : "aa",
                 clean_name[0] ? clean_name : "kept", is_authoritative);
        } else {
            unlink(tmp);
            mlog("DB: ERROR saving %s (ENOSPC/IO) -> kept existing DB intact", mac12);
        }
    }
    pthread_mutex_unlock(&g_db_mu);
}

static void upsert_saved_device(const char *mac_in, int proto, const char *raw_name) {
    upsert_saved_device_ex(mac_in, proto, raw_name, 0);
}

static int delete_saved_device(const char *mac_in) {
    char mac12[13];
    if (!normalize_mac12(mac_in, mac12)) return 0;

    pthread_mutex_lock(&g_db_mu);
    SavedDevice devs[MAX_SAVED_DEVS];
    int count = load_saved_devices_locked(devs);
    int removed = 0;

    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", DEVICES_DB_PATH, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (f) {
        int io_ok = 1;
        for (int i = 0; i < count; i++) {
            if (strcasecmp(devs[i].mac, mac12) == 0) {
                removed = 1;
                continue;
            }
            if (fprintf(f, "%s|%s|%u|%s\n",
                        devs[i].mac,
                        devs[i].proto == PROTO_CP ? "cp" : "aa",
                        devs[i].last_used,
                        devs[i].name) < 0) {
                io_ok = 0;
                break;
            }
        }
        if (io_ok && (fflush(f) != 0 || fsync(fileno(f)) != 0)) io_ok = 0;
        if (fclose(f) != 0) io_ok = 0;
        if (io_ok) {
            rename(tmp, DEVICES_DB_PATH);
        } else {
            unlink(tmp);
            removed = 0;
            mlog("DB: ERROR deleting %s (ENOSPC/IO) -> kept existing DB intact", mac12);
        }
    }
    pthread_mutex_unlock(&g_db_mu);

    if (removed) {
        pthread_mutex_lock(&g_mu);
        if (strcasecmp(g_last_saved_mac, mac12) == 0) {
            g_last_saved_mac[0] = '\0';
            g_last_saved_name[0] = '\0';
            g_last_saved_proto = PROTO_ANY;
        }
        pthread_mutex_unlock(&g_mu);
        mlog("DB: deleted saved device %s", mac12);
    }
    return removed;
}

static int find_latest_cp_mac(char out_mac[16]) {
    out_mac[0] = '\0';
    pthread_mutex_lock(&g_db_mu);
    SavedDevice devs[MAX_SAVED_DEVS];
    int count = load_saved_devices_locked(devs);
    pthread_mutex_unlock(&g_db_mu);
    if (count <= 0) return 0;
    qsort(devs, (size_t)count, sizeof(SavedDevice), compare_devices_mru);
    for (int i = 0; i < count; i++) {
        if (devs[i].proto == PROTO_CP && devs[i].mac[0]) {
            snprintf(out_mac, 16, "%s", devs[i].mac);
            return 1;
        }
    }
    return 0;
}

static int is_saved_aa_mac(const char *mac12) {
    if (!mac12 || !mac12[0]) return 0;
    pthread_mutex_lock(&g_mu);
    int match = 0;
    for (int i = 0; i < g_aa_mac_count; i++) {
        if (strcasecmp(g_aa_macs[i], mac12) == 0) {
            match = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_mu);
    return match;
}

static int is_displayed_device_mac(const char *mac12) {
    if (!mac12 || !mac12[0]) return 0;
    pthread_mutex_lock(&g_mu);
    int match = 0;
    for (int i = 0; i < g_row_count; i++) {
        if ((g_rows[i].kind == ROW_DEVICE_CP || g_rows[i].kind == ROW_DEVICE_AA) &&
            g_rows[i].mac[0] && strcasecmp(g_rows[i].mac, mac12) == 0) {
            match = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_mu);
    return match;
}

static void reload_menu_rows_safe(void) {
    pthread_mutex_lock(&g_db_mu);
    SavedDevice devs[MAX_SAVED_DEVS];
    int count = load_saved_devices_locked(devs);
    pthread_mutex_unlock(&g_db_mu);

    MenuRow tmp[MAX_MENU_ROWS];
    int tmp_count = 0;
    int cp_single = 0;
    memset(tmp, 0, sizeof(tmp));
    if (g_op_mode == MODE_CP_ONLY) {
        SavedDevice cp_devs[MAX_SAVED_DEVS];
        int cp_count = 0;
        for (int i = 0; i < count; i++) {
            if (devs[i].proto == PROTO_CP) cp_devs[cp_count++] = devs[i];
        }
        if (cp_count == 0) {
            tmp[0].kind = ROW_FALLBACK_CP;
            strcpy(tmp[0].name, "CarPlay");
            tmp_count = 1;
            cp_single = 1;
        } else {
            qsort(cp_devs, (size_t)cp_count, sizeof(SavedDevice), compare_devices_mru);
            int show = cp_count > 3 ? 3 : cp_count;
            for (int i = 0; i < show; i++) {
                tmp[i].kind = ROW_DEVICE_CP;
                strcpy(tmp[i].mac, cp_devs[i].mac);
                snprintf(tmp[i].name, sizeof(tmp[i].name), "%s", cp_devs[i].name);
            }
            tmp[show].kind = ROW_ADD_NEW;
            strcpy(tmp[show].name, "Connect Other Device");
            tmp_count = show + 1;
        }
    } else if (count == 0) {
        tmp[0].kind = ROW_FALLBACK_CP;
        strcpy(tmp[0].name, "CarPlay");
        tmp[1].kind = ROW_FALLBACK_AA;
        strcpy(tmp[1].name, "Android Auto");
        tmp_count = 2;
    } else {
        qsort(devs, (size_t)count, sizeof(SavedDevice), compare_devices_mru);
        int show = count > 3 ? 3 : count;
        for (int i = 0; i < show; i++) {
            tmp[i].kind = (devs[i].proto == PROTO_CP) ? ROW_DEVICE_CP : ROW_DEVICE_AA;
            strcpy(tmp[i].mac, devs[i].mac);
            snprintf(tmp[i].name, sizeof(tmp[i].name), "%s", devs[i].name);
        }
        tmp[show].kind = ROW_ADD_NEW;
        strcpy(tmp[show].name, "Connect Other Device");
        tmp_count = show + 1;
    }

    int changed = 0;
    pthread_mutex_lock(&g_mu);
    g_aa_mac_count = 0;
    for (int i = 0; i < count && g_aa_mac_count < MAX_SAVED_DEVS; i++) {
        if (devs[i].proto == PROTO_AA && devs[i].mac[0]) {
            snprintf(g_aa_macs[g_aa_mac_count++], 16, "%s", devs[i].mac);
        }
    }
    if (cp_single != g_cp_only_single_card || tmp_count != g_row_count ||
        memcmp(tmp, g_rows, (size_t)tmp_count * sizeof(MenuRow)) != 0) {
        changed = 1;
        if (cp_single != g_cp_only_single_card) {
            /* M1 fix: clear any in-progress press across single-card <-> list layout flip */
            g_pressed = 0;
            g_long_press_fired = 0;
        }
        g_cp_only_single_card = cp_single;
        memcpy(g_rows, tmp, sizeof(g_rows));
        g_row_count = tmp_count;
        g_rows_version++;
        if (g_selected >= g_row_count) g_selected = g_row_count > 0 ? g_row_count - 1 : 0;

        if (g_state == ST_PAIRING) {
            g_active_row = -1;
            for (int i = 0; i < g_row_count; i++) {
                if (g_rows[i].kind == ROW_ADD_NEW) { g_active_row = i; break; }
            }
        } else if (g_state == ST_CONNECTING_DEV && g_target_mac[0]) {
            g_active_row = -1;
            for (int i = 0; i < g_row_count; i++) {
                if (g_rows[i].mac[0] && strcasecmp(g_rows[i].mac, g_target_mac) == 0) {
                    g_active_row = i;
                    break;
                }
            }
        }
        if (g_state == ST_DELETE_CONFIRM && g_delete_mac[0]) {
            g_delete_row = -1;
            for (int i = 0; i < g_row_count; i++) {
                if (g_rows[i].mac[0] && strcasecmp(g_rows[i].mac, g_delete_mac) == 0) {
                    g_delete_row = i;
                    g_selected = i;
                    break;
                }
            }
            if (g_delete_row < 0) {
                g_state = ST_IDLE;
                g_delete_mac[0] = '\0';
            }
        }
        g_dirty = 1;
        pthread_cond_signal(&g_cv);
    }
    pthread_mutex_unlock(&g_mu);

    if (changed) {
        mlog("Menu rows updated (%d rows): [0]=%s(%s) [1]=%s(%s)",
             tmp_count,
             tmp[0].name, tmp[0].mac,
             tmp_count > 1 ? tmp[1].name : "-",
             tmp_count > 1 ? tmp[1].mac : "-");
    }
}

/* ==================== AA Watchdog Helpers (link_type==1) ==================== */

static void write_ms_file(const char *path, int64_t val) {
    char tmp[96];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%lld\n", (long long)val);
    fclose(f);
    rename(tmp, path);
}

static int read_ms_file(const char *path, int64_t *out) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    long long v = 0;
    int ok = (fscanf(f, "%lld", &v) == 1);
    fclose(f);
    if (!ok) return -1;
    if (out) *out = (int64_t)v;
    return 0;
}

/* Keeps the tail of this boot's menu log in flash. rotate=0 overwrites the copy made earlier in the same boot. */
static void persist_menu_log(int rotate) {
    FILE *in = fopen(LOG_PATH, "r");
    if (!in) return;
    char *buf = (char *)malloc(PREV_LOG_MAX);
    if (buf) {
        if (fseek(in, 0, SEEK_END) == 0) {
            long sz = ftell(in);
            (void)fseek(in, sz > PREV_LOG_MAX ? sz - PREV_LOG_MAX : 0, SEEK_SET);
        }
        size_t n = fread(buf, 1, PREV_LOG_MAX, in);
        if (rotate) (void)rename(PREV_LOG_1, PREV_LOG_2);
        FILE *out = n > 0 ? fopen(PREV_LOG_1, "w") : NULL;
        if (out) {
            (void)fwrite(buf, 1, n, out);
            fclose(out);
        }
        free(buf);
    }
    fclose(in);
}

/* True while a browser holds a connection to the dashboard (port 80) */
static int dashboard_in_use(void) {
    static const char *const files[2] = { "/proc/net/tcp", "/proc/net/tcp6" };
    int found = 0;
    for (int i = 0; i < 2 && !found; i++) {
        FILE *f = fopen(files[i], "r");
        if (!f) continue;
        char line[256];
        while (!found && fgets(line, sizeof(line), f)) {
            unsigned port = 0, st = 0;
            if (sscanf(line, " %*d: %*[0-9A-Fa-f]:%x %*[0-9A-Fa-f]:%*x %x", &port, &st) == 2 &&
                port == 80 && st == 1) {
                found = 1;
            }
        }
        fclose(f);
    }
    return found;
}

/* True while stock submition.cgi replaces /usr/data/lib: a reboot now would leave a half-written overlay */
static int firmware_update_running(void) {
    DIR *d = opendir(PROC_DIR);
    if (!d) return 0;
    int found = 0;
    struct dirent *e;
    while (!found && (e = readdir(d)) != NULL) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        char path[300], comm[32] = {0};
        snprintf(path, sizeof(path), "%s/%s/comm", PROC_DIR, e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fgets(comm, sizeof(comm), f) && strncmp(comm, "submition.cgi", 13) == 0) found = 1;
        fclose(f);
    }
    closedir(d);
    return found;
}

/* Starts the return-to-menu grace period. Shared through /tmp because stock sdDongle forks a new child per session. */
static void aa_wd_mark_disconnected(void) {
    int64_t now = now_mono_ms();
    unlink(AA_WD_LIVE);
    unlink(TARGET_MAC_PATH);
    write_ms_file(AA_WD_DISC, now);
    write_ms_file(AA_WD_EVER_DISC, now);
}

static void aa_wd_reboot_to_menu(const char *reason) {
    mlog("AA_WD: %s -> rebooting to Jolion device menu", reason);
    persist_menu_log(1);
    int nfd = open(NO_AUTOCONN_FLAG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (nfd >= 0) close(nfd);
    unlink(NEXT_AA_FLAG);
    unlink(TARGET_MAC_PATH);
    unlink("/usr/data/property/persist.suding.connect.type");
    if (!g_real_prop_set_int) {
        g_real_prop_set_int = (PropSetIntFn)dlsym(RTLD_NEXT, "prop_set_int");
    }
    if (g_real_prop_set_int) {
        g_real_prop_set_int("persist.sys.link.type", 0);
    }
    FILE *pf = fopen(LINK_TYPE_PROP, "w");
    if (pf) {
        fputs("0", pf);
        fflush(pf);
        fsync(fileno(pf));
        fclose(pf);
    }
    sync();
    reboot(RB_AUTOBOOT);
    (void)system("setprop persist.sys.link.type 0; sync; reboot");
}

static void *aa_watchdog_thread(void *arg) {
    (void)arg;
    int64_t boot_ms = now_mono_ms();
    int ever_live = 0;
    int64_t last_disc_logged = 0;
    int64_t last_web_ms = 0;
    int hold_logged = 0;

    mlog("AA_WD: parent watchdog started (pid=%d, grace=12-30s, init_timeout=60s)", (int)getpid());

    while (1) {
        usleep(500000);
        int64_t now = now_mono_ms();

        if (access(AA_WD_LIVE, F_OK) == 0) {
            ever_live = 1;
            continue;
        }

        if (dashboard_in_use()) last_web_ms = now;
        int64_t disc_ms = 0, bt_ms = 0;
        if (read_ms_file(AA_WD_BT_RECONN, &bt_ms) != 0) bt_ms = 0;
        int have_disc = (read_ms_file(AA_WD_DISC, &disc_ms) == 0 && disc_ms > 0);

        /* deadline: when to go back to the menu. A phone seen on Bluetooth gets 15 s from then to start Android Auto
         * (car logs: 5-11 s), up to a fixed limit so that repeated Bluetooth reconnects cannot postpone it forever. */
        int64_t since_ms, deadline, limit;
        if (have_disc) {
            since_ms = disc_ms;
            deadline = disc_ms + (bt_ms >= disc_ms ? 20000 : 12000);
            limit = disc_ms + 30000;
        } else if (!ever_live) {
            since_ms = boot_ms;
            deadline = boot_ms + 60000;
            limit = boot_ms + 90000;
        } else {
            continue;
        }
        if (bt_ms >= since_ms && bt_ms + 15000 > deadline) deadline = bt_ms + 15000;
        if (deadline > limit) deadline = limit;

        if (have_disc) {
            if (disc_ms != last_disc_logged) {
                last_disc_logged = disc_ms;
                hold_logged = 0;
                mlog("AA_WD: tracking disconnect at %lldms (grace=%lldms)",
                     (long long)disc_ms, (long long)(deadline - disc_ms));
            }
        }
        if (now < deadline) continue;

        /* Do not cut off a log export or settings change: wait until the dashboard is quiet, 90 s past the deadline at
         * most. A running firmware update is never interrupted. */
        if (firmware_update_running() ||
            (last_web_ms > 0 && now - last_web_ms < 15000 && now - deadline < 90000)) {
            if (!hold_logged) {
                hold_logged = 1;
                mlog("AA_WD: dashboard in use -> holding the return to the menu");
            }
            continue;
        }
        if (access(AA_WD_LIVE, F_OK) == 0) {
            ever_live = 1;
            continue;
        }
        aa_wd_reboot_to_menu(have_disc ? "AA stayed disconnected past grace" : "AA never connected");
        sleep(5);
    }
    return NULL;
}

int switch_board_mode(int board, int mode) {
    if (!g_real_switch_board) {
        g_real_switch_board = (SwitchBoardFn)dlsym(RTLD_NEXT, "switch_board_mode");
    }
    if (g_aa_mode && g_op_mode != MODE_AA_ONLY && board == 1 && mode == 3) {
        uintptr_t ra = (uintptr_t)__builtin_return_address(0);
        if (ra >= ADDR_SD_FAKE_AUTO_EXIT_LO && ra < ADDR_SD_FAKE_AUTO_EXIT_HI) {
            aa_wd_mark_disconnected();
            mlog("AA_WD: AA disconnected (switch_board_mode from 0x%08x) -> 12s grace & iPhone unlocked",
                 (unsigned)ra);
        }
    }
    if (!g_real_switch_board) return -1;
    return g_real_switch_board(board, mode);
}

/* ==================== BT Event Interposer (MAC Filter + Auto-Save) ==================== */

static void *kick_wrong_bt_worker(void *arg) {
    uint32_t my_gen = (uint32_t)(uintptr_t)arg;
    usleep(220000);
    if (MENU_LIVE() && g_screen_running && g_commit_gen == my_gen) {
        mlog("BT filter: disconnecting mismatched phone (AT#CD)");
        send_bt_raw("AT#CD\r\n");
        if (g_state == ST_CONNECTING_DEV && g_target_mac[0]) {
            usleep(450000);
            if (MENU_LIVE() && g_screen_running && g_commit_gen == my_gen) {
                mlog("BT filter: retrying targeted AT#CC for %s", g_target_mac);
                send_bt_raw("AT#CC\r\n");
            }
        }
    }
    __sync_lock_release(&g_kick_wrong_busy);
    return NULL;
}

static void trigger_kick_wrong(uint32_t gen) {
    if (__sync_lock_test_and_set(&g_kick_wrong_busy, 1) != 0) return;
    if (spawn_detached_small(kick_wrong_bt_worker, (void *)(uintptr_t)gen) != 0) {
        __sync_lock_release(&g_kick_wrong_busy);
    }
}

static void maybe_save_bt_device(const char *mac, int proto, const char *name) {
    if (!mac || !mac[0] || (proto != PROTO_CP && proto != PROTO_AA)) return;
    int need = 0;
    pthread_mutex_lock(&g_mu);
    if (strcasecmp(mac, g_last_saved_mac) != 0 || proto != g_last_saved_proto) {
        need = 1;
    } else if (name && name[0] && strcmp(name, g_last_saved_name) != 0) {
        need = 1;
    }
    if (need) {
        snprintf(g_last_saved_mac, sizeof(g_last_saved_mac), "%s", mac);
        g_last_saved_proto = proto;
        if (name && name[0]) {
            snprintf(g_last_saved_name, sizeof(g_last_saved_name), "%s", name);
        }
    }
    pthread_mutex_unlock(&g_mu);
    if (!need) return;

    upsert_saved_device(mac, proto, name);

    if (g_active) {
        reload_menu_rows_safe();
    }
}

static void *kick_idle_bt_worker(void *arg) {
    (void)arg;
    if (MENU_LIVE() && g_state == ST_IDLE) {
        send_bt_raw("AT#CD\r\n");
        usleep(120000);
        if (MENU_LIVE() && g_state == ST_IDLE) {
            send_bt_raw("AT#P0\r\n");
        }
    }
    __sync_lock_release(&g_kick_idle_busy);
    return NULL;
}

static void trigger_kick_idle(void) {
    if (__sync_lock_test_and_set(&g_kick_idle_busy, 1) != 0) return;
    if (spawn_detached_small(kick_idle_bt_worker, NULL) != 0) {
        __sync_lock_release(&g_kick_idle_busy);
    }
}

void _ZN16BtServicePrivate7msgProcEPKc(void *self, const char *msg) {
    if (!g_real_bt_msg_proc) {
        g_real_bt_msg_proc = (BtMsgProcFn)dlsym(RTLD_NEXT, "_ZN16BtServicePrivate7msgProcEPKc");
    }
    if ((MENU_LIVE() || g_aa_mode) && msg) {
        if (MENU_LIVE() && (g_state == ST_IDLE || g_state == ST_DELETE_CONFIRM)) {
            if (strncmp(msg, "IA", 2) == 0) {
                pthread_mutex_lock(&g_mu);
                g_cur_bt_mac[0] = '\0';
                g_cur_bt_name[0] = '\0';
                g_cur_bt_proto = PROTO_ANY;
                g_last_saved_mac[0] = '\0';
                g_last_saved_name[0] = '\0';
                g_last_saved_proto = PROTO_ANY;
                g_block_cur_bt = 0;
                pthread_mutex_unlock(&g_mu);
            } else if (strncmp(msg, "JH", 2) == 0 ||
                       strncmp(msg, "AA", 2) == 0 ||
                       strncmp(msg, "SI", 2) == 0 ||
                       strstr(msg, "00000000DECAFADE") != NULL ||
                       strncmp(msg, "UU", 2) == 0 ||
                       strncmp(msg, "SA", 2) == 0 ||
                       strncmp(msg, "IB", 2) == 0 || strncmp(msg, "IC", 2) == 0 ||
                       strncmp(msg, "IG", 2) == 0 || strncmp(msg, "II", 2) == 0 ||
                       strncmp(msg, "MA", 2) == 0 || strncmp(msg, "MC", 2) == 0 ||
                       strncmp(msg, "MG", 2) == 0 || strncmp(msg, "PP", 2) == 0) {
                if (strncmp(msg, "JH", 2) == 0 || strncmp(msg, "AA", 2) == 0 ||
                    strstr(msg, "00000000DECAFADE") != NULL) {
                    mlog("BT idle guard: blocked [%.24s] in state=%d -> kicking AT#CD + AT#P0", msg, g_state);
                    trigger_kick_idle();
                }
                g_block_cur_bt = 1;
                return;
            }
        }
        if (strncmp(msg, "JH", 2) == 0) {
            if (g_aa_mode && g_op_mode != MODE_AA_ONLY && access(AA_WD_LIVE, F_OK) != 0) {
                write_ms_file(AA_WD_BT_RECONN, now_mono_ms()); /* phone is here: give it time to start AA */
            }
            char mac12[13];
            if (normalize_mac12(msg + 2, mac12)) {
                char target_snap[16] = {0};
                char pairing_ok_snap[16] = {0};
                int cur_state = ST_IDLE;
                int cur_single = 0;
                uint32_t cur_gen = 0;
                pthread_mutex_lock(&g_mu);
                strcpy(g_cur_bt_mac, mac12);
                g_cur_bt_name[0] = '\0';
                g_cur_bt_proto = PROTO_ANY;
                g_block_cur_bt = 0;
                cur_state = g_state;
                cur_single = g_cp_only_single_card;
                cur_gen = g_commit_gen;
                snprintf(target_snap, sizeof(target_snap), "%s", g_target_mac);
                snprintf(pairing_ok_snap, sizeof(pairing_ok_snap), "%s", g_pairing_accepted_mac);
                pthread_mutex_unlock(&g_mu);

                if (MENU_LIVE() && g_op_mode == MODE_CP_ONLY && is_saved_aa_mac(mac12)) {
                    g_block_cur_bt = 1;
                    mlog("CP_ONLY: blocked known Android MAC %s at JH -> kicking!", mac12);
                    trigger_kick_wrong(cur_gen);
                    return;
                }
                if (MENU_LIVE() && !cur_single && cur_state == ST_CONNECTING_DEV && target_snap[0] != '\0') {
                    if (strcasecmp(mac12, target_snap) != 0) {
                        g_block_cur_bt = 1;
                        mlog("BT MAC filter: incoming %s != target %s -> blocking & kicking!",
                             mac12, target_snap);
                        trigger_kick_wrong(cur_gen);
                        return;
                    } else {
                        mlog("BT MAC filter: exact target %s connected!", mac12);
                    }
                } else if (MENU_LIVE() && !cur_single && cur_state == ST_PAIRING && is_displayed_device_mac(mac12)) {
                    /* H1 fix: if this phone was already accepted in this pairing session, do not kick on brief BT drop/reconnect */
                    if (pairing_ok_snap[0] && strcasecmp(mac12, pairing_ok_snap) == 0) {
                        mlog("BT pairing: allowing reconnect of mid-pairing phone %s", mac12);
                    } else {
                        g_block_cur_bt = 1;
                        mlog("BT pairing filter: incoming %s already in device list -> blocking & kicking!",
                             mac12);
                        trigger_kick_wrong(cur_gen);
                        return;
                    }
                } else if (MENU_LIVE() && cur_state == ST_PAIRING) {
                    pthread_mutex_lock(&g_mu);
                    if (g_state == ST_PAIRING) {
                        snprintf(g_pairing_accepted_mac, sizeof(g_pairing_accepted_mac), "%s", mac12);
                    }
                    pthread_mutex_unlock(&g_mu);
                }
            }
        } else if (strncmp(msg, "SA", 2) == 0) {
            if (g_block_cur_bt) return;
            char clean[96];
            rx_clean_device_name(msg + 2, clean, sizeof(clean));
            char mac_snap[16] = {0};
            int proto_snap = PROTO_ANY;
            pthread_mutex_lock(&g_mu);
            snprintf(g_cur_bt_name, sizeof(g_cur_bt_name), "%s", clean);
            snprintf(mac_snap, sizeof(mac_snap), "%s", g_cur_bt_mac);
            proto_snap = g_cur_bt_proto;
            pthread_mutex_unlock(&g_mu);
            mlog("BT event: device name=[%s] mac=[%s] proto=%d", clean, mac_snap, proto_snap);
            if (mac_snap[0] && proto_snap != PROTO_ANY && clean[0]) {
                maybe_save_bt_device(mac_snap, proto_snap, clean);
            }
        } else if (strncmp(msg, "IA", 2) == 0) {
            pthread_mutex_lock(&g_mu);
            g_cur_bt_mac[0] = '\0';
            g_cur_bt_name[0] = '\0';
            g_cur_bt_proto = PROTO_ANY;
            g_last_saved_mac[0] = '\0';
            g_last_saved_name[0] = '\0';
            g_last_saved_proto = PROTO_ANY;
            g_block_cur_bt = 0;
            pthread_mutex_unlock(&g_mu);
        } else if (strncmp(msg, "AA", 2) == 0) {
            if (g_block_cur_bt) return;
            if (MENU_LIVE() && g_op_mode == MODE_CP_ONLY) {
                g_block_cur_bt = 1;
                mlog("CP_ONLY: blocked Android Auto BT session -> kicking!");
                trigger_kick_wrong(g_commit_gen);
                return;
            }
            char mac_snap[16] = {0}, name_snap[96] = {0};
            pthread_mutex_lock(&g_mu);
            g_cur_bt_proto = PROTO_AA;
            snprintf(mac_snap, sizeof(mac_snap), "%s", g_cur_bt_mac);
            snprintf(name_snap, sizeof(name_snap), "%s", g_cur_bt_name);
            pthread_mutex_unlock(&g_mu);
            if (mac_snap[0]) {
                maybe_save_bt_device(mac_snap, PROTO_AA, name_snap);
            }
        } else if (!g_aa_mode &&
                   (strstr(msg, "00000000DECAFADE") != NULL || strncmp(msg, "SIFF5A", 6) == 0)) {
            if (g_block_cur_bt) return;
            char mac_snap[16] = {0}, name_snap[96] = {0};
            int allow_cp = 0;
            pthread_mutex_lock(&g_mu);
            if (g_cur_bt_proto != PROTO_AA) {
                g_cur_bt_proto = PROTO_CP;
                allow_cp = 1;
                if (g_active && (g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING)) {
                    g_live_session_started = 1;
                }
                snprintf(mac_snap, sizeof(mac_snap), "%s", g_cur_bt_mac);
                snprintf(name_snap, sizeof(name_snap), "%s", g_cur_bt_name);
            }
            pthread_mutex_unlock(&g_mu);
            if (allow_cp && mac_snap[0]) {
                maybe_save_bt_device(mac_snap, PROTO_CP, name_snap);
            }
        } else if (g_block_cur_bt &&
                   (strncmp(msg, "SI", 2) == 0 || strncmp(msg, "UU", 2) == 0 ||
                    strncmp(msg, "IB", 2) == 0 || strncmp(msg, "IC", 2) == 0 ||
                    strncmp(msg, "IG", 2) == 0 || strncmp(msg, "II", 2) == 0 ||
                    strncmp(msg, "MA", 2) == 0 || strncmp(msg, "MC", 2) == 0 ||
                    strncmp(msg, "MG", 2) == 0 || strncmp(msg, "PP", 2) == 0)) {
            return;
        }
    }
    if (g_real_bt_msg_proc) {
        g_real_bt_msg_proc(self, msg);
    }
}

/* ==================== Dynamic Protocol Isolation Hooks ==================== */

int prop_get_string(const char *key, char *val) {
    if (!g_real_prop_get_str) {
        g_real_prop_get_str = (PropGetStrFn)dlsym(RTLD_NEXT, "prop_get_string");
    }
    if (key && val && strcmp(key, "persist.suding.connect.type") == 0) {
        if (g_active && !g_menu_failed) {
            if (g_op_mode == MODE_CP_ONLY) {
                strcpy(val, "carplay");
                return 8;
            }
            if (g_state == ST_CONNECTING_DEV) {
                if (g_target_proto == PROTO_CP) {
                    strcpy(val, "carplay");
                    return 8; /* L1 fix: match libSdUtils prop_get_string strlen+1 */
                } else if (g_target_proto == PROTO_AA) {
                    strcpy(val, "auto");
                    return 5;
                }
            }
            val[0] = '\0';
            return 1;
        } else if (g_aa_mode) {
            if (g_op_mode == MODE_AA_ONLY) {
                strcpy(val, "auto");
                return 5;
            }
            if (access(AA_WD_EVER_DISC, F_OK) == 0 && access(AA_WD_LIVE, F_OK) != 0) {
                val[0] = '\0';
                return 1;
            }
        }
    }
    if (!g_real_prop_get_str) return -1;
    return g_real_prop_get_str(key, val);
}

/* After the switch to AA, stock msgProc waits 1 s and runs system("reboot"). With the 1920x720 menu loaded that can fail
 * silently (no child process is started on this 64 MiB unit), which leaves link_type=1 without a reboot and makes every
 * later tap time out. Give the stock reboot time to happen, then reboot directly, which needs no new process. */
static void *aa_switch_reboot_worker(void *arg) {
    (void)arg;
    persist_menu_log(1);
    usleep(3000000);
    mlog("AA switch: stock reboot did not happen -> rebooting directly");
    persist_menu_log(0);
    sync();
    reboot(RB_AUTOBOOT);
    mlog("AA switch: direct reboot failed errno=%d", errno);
    return NULL;
}

int prop_set_int(const char *key, int val) {
    if (!g_real_prop_set_int) {
        g_real_prop_set_int = (PropSetIntFn)dlsym(RTLD_NEXT, "prop_set_int");
    }
    if (g_aa_mode && g_op_mode != MODE_AA_ONLY && key && strcmp(key, "sys.auto.connect.state") == 0) {
        int64_t now = now_mono_ms();
        if (val == 2) {
            write_ms_file(AA_WD_LIVE, now);
            unlink(AA_WD_DISC);
            mlog("AA_WD: live AA connected (sys.auto.connect.state=2) -> grace timer cancelled");
        } else if (val == 1) {
            if (access(AA_WD_DISC, F_OK) == 0) {
                write_ms_file(AA_WD_BT_RECONN, now);
                mlog("AA_WD: Android BT reconnecting during grace -> extending grace");
            }
        }
    }
    int aa_switch = 0;
    if (MENU_LIVE() && key && strcmp(key, "persist.sys.link.type") == 0) {
        void *ra = __builtin_return_address(0);
        Dl_info dli;
        memset(&dli, 0, sizeof(dli));
        uintptr_t off = 0;
        if (dladdr(ra, &dli) && dli.dli_fbase) {
            off = (uintptr_t)ra - (uintptr_t)dli.dli_fbase;
        }
        mlog("prop_set_int(persist.sys.link.type, %d) from %s+0x%x (state=%d proto=%d)",
             val, (dli.dli_fname ? dli.dli_fname : "?"), (unsigned)off, g_state, g_target_proto);

        if (g_op_mode == MODE_CP_ONLY && val == 1) {
            mlog("CP_ONLY: blocked persist.sys.link.type=1 -> kicking BT");
            trigger_kick_wrong(g_commit_gen);
            return 0;
        }

        if (g_state == ST_IDLE || g_state == ST_DELETE_CONFIRM) {
            mlog("BT idle guard: blocked persist.sys.link.type=%d while in state=%d", val, g_state);
            return 0;
        }

        int is_sdcommon = (dli.dli_fname && strstr(dli.dli_fname, "libSdCommon") != NULL);
        if (is_sdcommon && off == LIBSD_OFF_REJECT_LINK_SET) {
            mlog("BT filter: blocked link_type=%d from rejected phone path -> kicking BT", val);
            trigger_kick_wrong(g_commit_gen);
            return 0;
        }

        if (val == 1 && ((is_sdcommon && off == LIBSD_OFF_SWITCH_AA_SET) || g_target_proto == PROTO_AA || g_state == ST_PAIRING)) {
            char cur_mac_snap[16] = {0}, cur_name_snap[96] = {0}, tgt_snap[16] = {0};
            pthread_mutex_lock(&g_mu);
            snprintf(cur_mac_snap, sizeof(cur_mac_snap), "%s", g_cur_bt_mac);
            snprintf(cur_name_snap, sizeof(cur_name_snap), "%s", g_cur_bt_name);
            snprintf(tgt_snap, sizeof(tgt_snap), "%s", g_target_mac);
            pthread_mutex_unlock(&g_mu);
            const char *aa_mac = cur_mac_snap[0] ? cur_mac_snap : (tgt_snap[0] ? tgt_snap : "1");
            if (cur_mac_snap[0]) {
                upsert_saved_device(cur_mac_snap, PROTO_AA, cur_name_snap);
            }
            mlog("ANDROID CONNECTED! Writing .next_boot_aa=[%s] for targeted one-shot AA boot", aa_mac);
            FILE *f = fopen(NEXT_AA_FLAG, "w");
            if (f) {
                fprintf(f, "%s\n", aa_mac);
                fflush(f);
                fsync(fileno(f));
                fclose(f);
                aa_switch = 1;
            }
        }
    }
    if (aa_switch) {
        pthread_mutex_lock(&g_mu);
        g_aa_switch_on = 1;
        g_aa_switch_gen = g_commit_gen;
        g_dirty = 1;
        pthread_cond_signal(&g_cv);
        pthread_mutex_unlock(&g_mu);
    }
    int ret = g_real_prop_set_int ? g_real_prop_set_int(key, val) : -1;
    if (aa_switch && spawn_detached_small(aa_switch_reboot_worker, NULL) != 0) {
        mlog("AA switch: could not start the reboot fallback thread");
    }
    return ret;
}

/*
 * Force Display hook for Haval Jolion (replaces getScreenModeFromInitMode in sdDongle):
 * Forces initial boot screen into our Apple x Haval menu once (!g_initial_force_done),
 * then honors Haval OEM screen takeovers cleanly (e.g. the "Return to car" button, MENU, MAP, CLIMATE).
 */
static int my_sd_getScreenModeFromInitMode(const int32_t *m) {
    if (!m) return 1;
    int type = m[0], prio = m[1], take = m[2], borrow = m[3];
    mlog("getScreenModeFromInitMode: type=%d prio=%d take=%d bro=%d state=%d initDone=%d",
         type, prio, take, borrow, g_state, g_initial_force_done);

    if (!g_menu_failed && !g_initial_force_done && g_state == ST_IDLE && type == 1 && prio == 500 && take == 500) {
        *(volatile uint32_t *)ADDR_SD_BORROW_FLAG = 0;
        *(volatile uint32_t *)ADDR_SD_BORROW_REF = 0;
        mlog("FORCE_DISPLAY (initial boot): Haval initMode -> returning 1 for showNativeUI()");
        return 1;
    }

    /* M1 fix: match exact stock getScreenModeFromInitMode semantics (take/borrow==100 -> 1; 500/1000 -> 0) */
    if (type == 1) {
        if (prio != 500) return 1;
        if (take == 500 || take == 1000) return 0;
        return 1;
    }
    if (type == 3) {
        if (prio != 500) return 1;
        if (borrow == 500 || borrow == 1000) return 0;
        return 1;
    }
    return 1;
}

int _Z12send_commandPKc(const char *cmd) {
    if (!g_real_send_cmd) {
        g_real_send_cmd = (SendCmdFn)dlsym(RTLD_NEXT, "_Z12send_commandPKc");
    }
    if (!g_real_send_cmd) return -1;

    /* Stock re-opens Bluetooth (AT#P1) when an Android Auto session has ended. The switch_board_mode hook alone is not
     * enough: on Jolion it fires when the NEXT session starts, so a phone that left for good was never noticed. */
    if (g_aa_mode && g_op_mode != MODE_AA_ONLY && cmd && strncmp(cmd, "AT#P1", 5) == 0 &&
        access(AA_WD_LIVE, F_OK) == 0) {
        aa_wd_mark_disconnected();
        mlog("AA_WD: AA session ended (AT#P1) -> back to the menu unless the phone returns");
    }

    if (MENU_LIVE() && g_state == ST_IDLE && cmd) {
        if (strncmp(cmd, "AT#CC", 5) == 0 || strncmp(cmd, "AT#P1", 5) == 0) {
            mlog("BT gate: suppressed %.5s while waiting on menu", cmd);
            return 0;
        }
        if (!g_bt_gate_sent && strncmp(cmd, "AT#QN", 5) == 0) {
            int ret = g_real_send_cmd(cmd);
            g_bt_gate_sent = 1;
            mlog("BT gate: initial AT#QN seen -> sending AT#P0 to hold manual menu");
            g_real_send_cmd("AT#P0\r\n");
            return ret;
        }
    }
    return g_real_send_cmd(cmd);
}

/* ==================== Active Targeted Connect / Pairing Worker ==================== */

typedef struct {
    int      row_idx;
    int      row_kind;
    char     mac[16];
    uint32_t gen;
} CommitArgs;

static void worker_leave(void) {
    pthread_mutex_lock(&g_mu);
    if (g_commit_worker_count > 0) g_commit_worker_count--;
    pthread_mutex_unlock(&g_mu);
}

static void *commit_worker(void *arg) {
    CommitArgs *ca = (CommitArgs *)arg;
    int row_idx = ca->row_idx;
    int row_kind = ca->row_kind;
    char mac[16];
    strcpy(mac, ca->mac);
    uint32_t my_gen = ca->gen;
    free(ca);

    int need_open_bt = 0;
    pthread_mutex_lock(&g_mu);
    if (g_commit_gen != my_gen || (g_state != ST_CONNECTING_DEV && g_state != ST_PAIRING)) {
        pthread_mutex_unlock(&g_mu);
        return NULL;
    }
    g_commit_worker_count++;
    if (!g_bt_opened) {
        g_bt_opened = 1;
        need_open_bt = 1;
    }
    pthread_mutex_unlock(&g_mu);

    set_bt_idle_flag(0);
    if (row_kind == ROW_DEVICE_CP || row_kind == ROW_DEVICE_AA) {
        write_target_mac_file(mac);
    } else {
        unlink(TARGET_MAC_PATH);
    }

    if (need_open_bt) {
        mlog("COMMIT row=%d kind=%d mac=[%s]: opening BT (AT#P1)", row_idx, row_kind, mac);
        if (g_commit_gen == my_gen) send_bt_raw("AT#P1\r\n");
        usleep(1200000);
    } else {
        mlog("COMMIT row=%d kind=%d mac=[%s]: live switch -> AT#CD then reconnect", row_idx, row_kind, mac);
        if (g_commit_gen == my_gen) send_bt_raw("AT#CD\r\n");
        usleep(400000);
    }

    if (g_commit_gen != my_gen || g_live_session_started) {
        worker_leave();
        return NULL;
    }

    if (row_kind == ROW_ADD_NEW) {
        mlog("PAIRING MODE: discoverable as Haval-wireless, waiting for new phone...");
        worker_leave();
        return NULL;
    }

    if (g_commit_gen == my_gen) send_bt_raw("AT#CC\r\n");

    int matched_bt = 0;
    for (int step = 0; step < 9; step++) {
        usleep(500000);
        if (g_commit_gen != my_gen || g_live_session_started) {
            worker_leave();
            return NULL;
        }
        pthread_mutex_lock(&g_mu);
        matched_bt = (mac[0] && g_cur_bt_mac[0] && strcasecmp(g_cur_bt_mac, mac) == 0);
        pthread_mutex_unlock(&g_mu);
        if (matched_bt) break;
    }

    if (!matched_bt && g_commit_gen == my_gen && !g_live_session_started && g_state == ST_CONNECTING_DEV) {
        mlog("COMMIT row=%d: retry AT#CC for [%s]", row_idx, mac);
        send_bt_raw("AT#CC\r\n");
    }

    int max_steps = (row_kind == ROW_DEVICE_CP || row_kind == ROW_DEVICE_AA) ? 12 : 36;
    for (int step = 0; step < max_steps; step++) {
        usleep(500000);
        if (g_commit_gen != my_gen || g_live_session_started) {
            worker_leave();
            return NULL;
        }
        if (!matched_bt && mac[0]) {
            pthread_mutex_lock(&g_mu);
            matched_bt = (g_cur_bt_mac[0] && strcasecmp(g_cur_bt_mac, mac) == 0);
            pthread_mutex_unlock(&g_mu);
            if (matched_bt) {
                max_steps = step + 28;
            }
        }
    }

    int do_timeout = 0;
    pthread_mutex_lock(&g_mu);
    if (g_commit_gen == my_gen && !g_live_session_started && g_state == ST_CONNECTING_DEV) {
        do_timeout = 1;
        g_bt_opened = 0;
        g_state = ST_IDLE;
        g_active_row = -1;
        g_target_mac[0] = '\0';
        g_target_proto = PROTO_ANY;
        g_timeout_row = (row_idx >= 0 && row_idx < g_row_count) ? row_idx : -1;
        g_timeout_until_ms = now_mono_ms() + 2600;
        g_dirty = 1;
        pthread_cond_signal(&g_cv);
    }
    if (g_commit_worker_count > 0) g_commit_worker_count--;
    pthread_mutex_unlock(&g_mu);

    if (do_timeout) {
        mlog("COMMIT TIMEOUT: [%s] did not enter live session -> returning to idle", mac);
        set_bt_idle_flag(1);
        unlink(TARGET_MAC_PATH);
        if (g_commit_gen == my_gen) send_bt_raw("AT#CD\r\n");
        usleep(150000);
        if (g_commit_gen == my_gen) send_bt_raw("AT#P0\r\n");
    }
    return NULL;
}

static void disassoc_wifi_stas(void);

typedef struct {
    char     mac[16];
    uint32_t gen;
    int      open_only;
} CpOnlyArgs;

static void *cp_only_connect_worker(void *arg) {
    CpOnlyArgs *ca = (CpOnlyArgs *)arg;
    char mac[16];
    strcpy(mac, ca->mac);
    uint32_t my_gen = ca->gen;
    int open_only = ca->open_only;
    free(ca);

    int need_open_bt = 0;
    pthread_mutex_lock(&g_mu);
    if (g_commit_gen != my_gen || g_op_mode != MODE_CP_ONLY ||
        (g_state != ST_CONNECTING_DEV && g_state != ST_PAIRING)) {
        pthread_mutex_unlock(&g_mu);
        return NULL;
    }
    g_commit_worker_count++;
    if (!g_bt_opened) {
        g_bt_opened = 1;
        need_open_bt = 1;
    }
    pthread_mutex_unlock(&g_mu);

    /* L7 fix: perform file I/O outside g_mu */
    set_bt_idle_flag(0);
    if (!open_only && mac[0]) {
        write_target_mac_file(mac);
    } else {
        unlink(TARGET_MAC_PATH);
    }

    if (open_only) {
        mlog("CP_ONLY: post-session open CarPlay discovery (AT#CD -> AT#P1, gen=%u)", my_gen);
        disassoc_wifi_stas();
        if (g_commit_gen == my_gen) send_bt_raw("AT#CD\r\n");
        usleep(350000);
        if (g_commit_gen == my_gen) send_bt_raw("AT#P1\r\n");
        worker_leave();
        return NULL;
    }

    if (need_open_bt) {
        mlog("CP_ONLY: opening BT (AT#P1) for mac=[%s] (gen=%u)", mac[0] ? mac : "ANY", my_gen);
        if (g_commit_gen == my_gen) send_bt_raw("AT#P1\r\n");
        usleep(1000000);
    } else {
        mlog("CP_ONLY: re-triggering CarPlay connect for mac=[%s] (gen=%u)", mac[0] ? mac : "ANY", my_gen);
        if (g_commit_gen == my_gen) send_bt_raw("AT#CD\r\n");
        usleep(400000);
        if (g_commit_gen == my_gen) send_bt_raw("AT#P1\r\n");
        usleep(250000);
    }

    if (g_commit_gen != my_gen || g_live_session_started) {
        worker_leave();
        return NULL;
    }

    /* Phase 1: Actively dial most recently used CarPlay iPhone if known (~6s across 2 attempts) */
    if (mac[0]) {
        if (g_commit_gen == my_gen) send_bt_raw("AT#CC\r\n");
        int matched_bt = 0;
        for (int step = 0; step < 6; step++) {
            usleep(500000);
            if (g_commit_gen != my_gen || g_live_session_started) {
                worker_leave();
                return NULL;
            }
            pthread_mutex_lock(&g_mu);
            matched_bt = (g_cur_bt_mac[0] && !g_block_cur_bt);
            pthread_mutex_unlock(&g_mu);
            if (matched_bt) break;
        }
        if (!matched_bt && g_commit_gen == my_gen && !g_live_session_started) {
            mlog("CP_ONLY: retry AT#CC for [%s]", mac);
            send_bt_raw("AT#CC\r\n");
            for (int step = 0; step < 6; step++) {
                usleep(500000);
                if (g_commit_gen != my_gen || g_live_session_started) {
                    worker_leave();
                    return NULL;
                }
                pthread_mutex_lock(&g_mu);
                matched_bt = (g_cur_bt_mac[0] && !g_block_cur_bt);
                pthread_mutex_unlock(&g_mu);
                if (matched_bt) break;
            }
        }
        if (matched_bt) {
            for (int step = 0; step < 36; step++) {
                usleep(500000);
                if (g_commit_gen != my_gen || g_live_session_started) {
                    worker_leave();
                    return NULL;
                }
            }
        }
    }

    /* Phase 2: Open CarPlay-only discovery so any paired or new iPhone can connect */
    int entered_open = 0;
    pthread_mutex_lock(&g_mu);
    if (g_commit_gen == my_gen && !g_live_session_started && g_op_mode == MODE_CP_ONLY) {
        g_state = ST_PAIRING;
        g_target_mac[0] = '\0';
        g_target_proto = PROTO_CP;
        g_block_cur_bt = 0;
        g_dirty = 1;
        entered_open = 1;
        pthread_cond_signal(&g_cv);
    }
    if (g_commit_worker_count > 0) g_commit_worker_count--;
    pthread_mutex_unlock(&g_mu);

    if (entered_open) {
        unlink(TARGET_MAC_PATH);
        /* M3 fix: explicitly re-open BT visibility/page-scan on entering Phase 2 */
        if (g_commit_gen == my_gen) send_bt_raw("AT#P1\r\n");
        mlog("CP_ONLY: Phase 2 open CarPlay discovery (AT#P1, any iPhone welcome, Android blocked)");
    }
    return NULL;
}

static void trigger_cp_only_connect(int open_only, const char *reason) {
    char cp_mac[16] = {0};
    if (!open_only) {
        (void)find_latest_cp_mac(cp_mac);
    }

    CpOnlyArgs *ca = (CpOnlyArgs *)calloc(1, sizeof(CpOnlyArgs));
    if (!ca) return;

    pthread_mutex_lock(&g_mu);
    g_live_session_started = 0; /* H1 fix: clear stale live flag on every new connect */
    g_pairing_accepted_mac[0] = '\0';
    g_boot_autoconn_done = 1;
    g_autoconn_armed = 0;
    g_commit_gen++;
    g_block_cur_bt = 0;
    g_target_proto = PROTO_CP;
    if (!open_only && cp_mac[0]) {
        g_state = ST_CONNECTING_DEV;
        snprintf(g_target_mac, sizeof(g_target_mac), "%s", cp_mac);
    } else {
        g_state = ST_PAIRING;
        g_target_mac[0] = '\0';
    }
    ca->gen = g_commit_gen;
    ca->open_only = open_only;
    snprintf(ca->mac, sizeof(ca->mac), "%s", cp_mac);
    g_dirty = 1;
    pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_mu);

    mlog("CP_ONLY trigger (%s): open_only=%d target=[%s] gen=%u",
         reason, open_only, cp_mac[0] ? cp_mac : "ANY", ca->gen);
    if (spawn_detached_small(cp_only_connect_worker, ca) != 0) {
        free(ca);
    }
}

/* ==================== Shared Menu Actions (Touchscreen + Remote Touch) ==================== */

static void disassoc_wifi_stas(void) {
    (void)system(
        "for s in $(hostapd_cli -i wlan0 all_sta 2>/dev/null | grep -E '^[0-9a-f]{2}:'); do "
        "hostapd_cli -i wlan0 disassociate \"$s\" >/dev/null 2>&1; "
        "done; "
        "for s in $(wpa_cli -p /var/run/hostapd/ -i wlan0 list_sta 2>/dev/null); do "
        "wpa_cli -p /var/run/hostapd/ -i wlan0 disassociate \"$s\" >/dev/null 2>&1; "
        "done"
    );
}

static void *cancel_bt_worker(void *arg) {
    uint32_t my_gen = (uint32_t)(uintptr_t)arg;
    set_bt_idle_flag(1);
    unlink(TARGET_MAC_PATH);
    send_bt_raw("AT#CD\r\n");
    usleep(120000);
    if (MENU_LIVE() && g_commit_gen == my_gen && g_state == ST_IDLE) {
        send_bt_raw("AT#P0\r\n");
        disassoc_wifi_stas();
        usleep(550000);
        if (MENU_LIVE() && g_commit_gen == my_gen && g_state == ST_IDLE) {
            send_bt_raw("AT#CD\r\n");
            send_bt_raw("AT#P0\r\n");
            disassoc_wifi_stas();
            usleep(900000);
            if (MENU_LIVE() && g_commit_gen == my_gen && g_state == ST_IDLE) {
                unlink(TARGET_MAC_PATH);
                set_bt_idle_flag(1);
                disassoc_wifi_stas();
            }
        }
        mlog("CANCEL worker: killed BT (AT#CD+AT#P0) & Wi-Fi STA (gen=%u) -> quiet idle", my_gen);
    }
    return NULL;
}

static void on_nav_direction(int dir, const char *src) {
    pthread_mutex_lock(&g_mu);
    /* M2 fix: always disarm boot auto-connect before single-card early return */
    if (g_autoconn_armed) {
        g_autoconn_armed = 0;
        g_boot_autoconn_done = 1;
        g_dirty = 1;
        pthread_cond_signal(&g_cv);
        mlog("AUTO_CONNECT: cancelled by %s nav", src);
    }
    if (g_cp_only_single_card) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    int cancelled_del = 0;
    if (g_state == ST_DELETE_CONFIRM) {
        g_state = ST_IDLE;
        g_delete_row = -1;
        g_delete_mac[0] = '\0';
        g_pressed = 0;
        g_dirty = 1;
        cancelled_del = 1;
    }
    int next = g_selected;
    if (g_row_count > 1) {
        next = (g_selected + (dir > 0 ? 1 : -1) + g_row_count) % g_row_count;
    }
    if (next != g_selected) {
        int64_t now = now_mono_ms();
        if (now - g_last_flip_ms >= 65) {
            g_last_flip_ms = now;
            g_selected = next;
            g_pressed = 0;
            g_timeout_row = -1;
            g_dirty = 1;
            mlog("%s move: dir=%d state=%d -> selected=%d (%s)",
                 src, dir, g_state, next, g_rows[next].name);
            pthread_cond_signal(&g_cv);
        }
    } else if (cancelled_del) {
        pthread_cond_signal(&g_cv);
    }
    pthread_mutex_unlock(&g_mu);
}

static void on_back_button(const char *src) {
    if (g_cp_only_single_card) {
        pthread_mutex_lock(&g_mu);
        g_autoconn_armed = 0;
        g_boot_autoconn_done = 1;
        g_dirty = 1;
        pthread_cond_signal(&g_cv);
        pthread_mutex_unlock(&g_mu);
        request_oem_ui(src);
        return;
    }

    int do_cancel_bt = 0;
    int do_oem_exit = 0;
    uint32_t cancel_gen = 0;

    pthread_mutex_lock(&g_mu);
    if (g_autoconn_armed) {
        g_autoconn_armed = 0;
        g_boot_autoconn_done = 1;
        g_dirty = 1;
        pthread_cond_signal(&g_cv);
        mlog("AUTO_CONNECT: cancelled by %s BACK", src);
    }
    if (g_state == ST_DELETE_CONFIRM) {
        g_state = ST_IDLE;
        g_delete_row = -1;
        g_delete_mac[0] = '\0';
        g_pressed = 0;
        g_dirty = 1;
        pthread_cond_signal(&g_cv);
    } else if (g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING) {
        g_pressed = 0;
        g_live_session_started = 0; /* H1 fix */
        g_pairing_accepted_mac[0] = '\0';
        g_commit_gen++;
        cancel_gen = g_commit_gen;
        g_state = ST_IDLE;
        g_active_row = -1;
        g_timeout_row = -1;
        g_target_mac[0] = '\0';
        g_target_proto = PROTO_ANY;
        g_block_cur_bt = 0;
        g_bt_opened = 0;
        g_dirty = 1;
        do_cancel_bt = 1;
        pthread_cond_signal(&g_cv);
    } else {
        do_oem_exit = 1;
    }
    pthread_mutex_unlock(&g_mu);

    if (do_cancel_bt) {
        mlog("%s BACK -> cancelled active connect/pairing -> ST_IDLE (gen=%u)", src, cancel_gen);
        set_bt_idle_flag(1);
        (void)spawn_detached_small(cancel_bt_worker, (void *)(uintptr_t)cancel_gen);
    } else if (do_oem_exit) {
        request_oem_ui(src);
    }
}

static void on_select_action(int down, int hold_ms, const char *src) {
    CommitArgs *ca = NULL;
    char del_mac[16] = {0};
    int do_cancel_bt = 0;
    int trigger_cp_now = 0;
    uint32_t cancel_gen = 0;

    pthread_mutex_lock(&g_mu);
    /* M2 fix: disarm boot auto-connect on press-down even on single card */
    if (g_autoconn_armed) {
        g_autoconn_armed = 0;
        g_boot_autoconn_done = 1;
        g_dirty = 1;
        pthread_cond_signal(&g_cv);
        mlog("AUTO_CONNECT: cancelled by %s select", src);
    }
    if (g_cp_only_single_card) {
        if (down) {
            if (!g_pressed) {
                g_pressed = 1;
                g_press_down_ms = now_mono_ms(); /* M1 fix */
                g_press_hold_threshold_ms = hold_ms;
                g_long_press_fired = 0;
                g_dirty = 1;
                pthread_cond_signal(&g_cv);
            }
        } else if (g_pressed) {
            g_pressed = 0;
            g_dirty = 1;
            trigger_cp_now = 1;
            pthread_cond_signal(&g_cv);
        }
        pthread_mutex_unlock(&g_mu);
        if (trigger_cp_now) {
            trigger_cp_only_connect(0, src);
        }
        return;
    }

    if (down) {
        if (!g_pressed) {
            g_pressed = 1;
            g_press_down_ms = now_mono_ms();
            g_press_hold_threshold_ms = hold_ms;
            g_long_press_fired = 0;
            g_timeout_row = -1;
            if (g_state == ST_DELETE_CONFIRM && g_selected != g_delete_row) {
                g_state = ST_IDLE;
                g_delete_row = -1;
                g_delete_mac[0] = '\0';
            }
            g_dirty = 1;
            mlog("%s select DOWN (row=%d state=%d: %s)", src, g_selected, g_state, g_rows[g_selected].name);
            pthread_cond_signal(&g_cv);
        }
    } else {
        if (g_long_press_fired) {
            g_long_press_fired = 0;
            g_pressed = 0;
            mlog("%s select UP consumed (long-press delete confirm active)", src);
        } else if (g_pressed && g_state == ST_DELETE_CONFIRM && g_selected == g_delete_row &&
                   g_delete_mac[0] != '\0') {
            snprintf(del_mac, sizeof(del_mac), "%s", g_delete_mac);
            g_pressed = 0;
            g_state = ST_IDLE;
            g_delete_row = -1;
            g_delete_mac[0] = '\0';
            g_active_row = -1;
            g_timeout_row = -1;
        } else if (g_pressed &&
                   (g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING) &&
                   g_selected == g_active_row && now_mono_ms() - g_commit_ms < 1500) {
            /* A double tap must not cancel the connection it has just started */
            g_pressed = 0;
            g_dirty = 1;
            mlog("%s select UP -> ignored (connect started %lldms ago)", src, (long long)(now_mono_ms() - g_commit_ms));
            pthread_cond_signal(&g_cv);
        } else if (g_pressed &&
                   (g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING) &&
                   g_selected == g_active_row) {
            g_pressed = 0;
            g_live_session_started = 0; /* H1 fix */
            g_pairing_accepted_mac[0] = '\0';
            g_commit_gen++;
            cancel_gen = g_commit_gen;
            g_state = ST_IDLE;
            g_active_row = -1;
            g_timeout_row = -1;
            g_target_mac[0] = '\0';
            g_target_proto = PROTO_ANY;
            g_block_cur_bt = 0;
            g_bt_opened = 0;
            g_dirty = 1;
            do_cancel_bt = 1;
            mlog("%s select UP -> IN-PLACE CANCEL active row=%d -> ST_IDLE (gen=%u)",
                 src, g_selected, cancel_gen);
            pthread_cond_signal(&g_cv);
        } else if (g_pressed) {
            g_pressed = 0;
            int idx = g_selected;
            if (idx >= 0 && idx < g_row_count) {
                const MenuRow *row = &g_rows[idx];
                g_live_session_started = 0; /* H1 fix */
                g_pairing_accepted_mac[0] = '\0';
                g_timeout_row = -1;
                g_delete_row = -1;
                g_active_row = idx;
                g_commit_gen++;
                g_commit_ms = now_mono_ms();
                g_block_cur_bt = 0;

                if (row->kind == ROW_ADD_NEW) {
                    g_state = ST_PAIRING;
                    g_target_mac[0] = '\0';
                    g_target_proto = PROTO_ANY;
                } else if (row->kind == ROW_DEVICE_CP || row->kind == ROW_FALLBACK_CP) {
                    g_state = ST_CONNECTING_DEV;
                    snprintf(g_target_mac, sizeof(g_target_mac), "%s", row->mac);
                    g_target_proto = PROTO_CP;
                } else {
                    g_state = ST_CONNECTING_DEV;
                    snprintf(g_target_mac, sizeof(g_target_mac), "%s", row->mac);
                    g_target_proto = PROTO_AA;
                }

                ca = (CommitArgs *)calloc(1, sizeof(CommitArgs));
                if (ca) {
                    ca->row_idx = idx;
                    ca->row_kind = row->kind;
                    snprintf(ca->mac, sizeof(ca->mac), "%s", row->mac);
                    ca->gen = g_commit_gen;
                }
                g_dirty = 1;
                mlog("%s select UP -> row=%d kind=%d mac=[%s] state=%d gen=%u",
                     src, idx, row->kind, row->mac, g_state, g_commit_gen);
            }
            pthread_cond_signal(&g_cv);
        }
    }

    pthread_mutex_unlock(&g_mu);

    if (do_cancel_bt) {
        set_bt_idle_flag(1);
        (void)spawn_detached_small(cancel_bt_worker, (void *)(uintptr_t)cancel_gen);
        return;
    }

    if (del_mac[0]) {
        mlog("%s select UP -> CONFIRMED DELETE mac=[%s]", src, del_mac);
        delete_saved_device(del_mac);
        reload_menu_rows_safe();
        return;
    }

    if (ca) {
        if (spawn_detached_small(commit_worker, ca) != 0) {
            free(ca);
        }
    }
}

/* ==================== Touchscreen + Remote Touch + Knob HID Hook ==================== */

static void on_touchscreen_event(int tip_down, int x, int y) {
    if (x < 0) x = 0; else if (x >= RX_W) x = RX_W - 1;
    if (y < 0) y = 0; else if (y >= RX_H) y = RX_H - 1;

    MenuRow snap[MAX_MENU_ROWS];
    int snap_cnt = 0;
    pthread_mutex_lock(&g_mu);
    memcpy(snap, g_rows, sizeof(snap));
    snap_cnt = g_row_count;
    pthread_mutex_unlock(&g_mu);

    int hit = g_cp_only_single_card
                  ? rx_hit_test_cp_only(x, y)
                  : rx_hit_test(x, y, snap, snap_cnt);

    if (tip_down && !g_ts_down) {
        g_ts_down = 1;
        g_ts_target = hit;
        if (hit == RX_HIT_OEM_BACK) {
            pthread_mutex_lock(&g_mu);
            if (g_autoconn_armed) {
                g_autoconn_armed = 0;
                g_boot_autoconn_done = 1;
            }
            g_oem_pressed = 1;
            g_dirty = 1;
            pthread_cond_signal(&g_cv);
            pthread_mutex_unlock(&g_mu);
            mlog("TOUCH down (%d,%d) -> OEM_BACK", x, y);
        } else if (hit >= 0) {
            if (!g_cp_only_single_card) {
                pthread_mutex_lock(&g_mu);
                g_selected = hit;
                pthread_mutex_unlock(&g_mu);
            }
            on_select_action(1, 1000, "TOUCH");
        } else {
            /* L1 fix: tapping empty background also cancels pending boot auto-connect and delete confirm */
            pthread_mutex_lock(&g_mu);
            if (g_autoconn_armed) {
                g_autoconn_armed = 0;
                g_boot_autoconn_done = 1;
                g_dirty = 1;
                pthread_cond_signal(&g_cv);
                mlog("AUTO_CONNECT: cancelled by TOUCH background");
            }
            if (g_state == ST_DELETE_CONFIRM) {
                g_state = ST_IDLE;
                g_delete_row = -1;
                g_delete_mac[0] = '\0';
                g_dirty = 1;
                pthread_cond_signal(&g_cv);
            }
            pthread_mutex_unlock(&g_mu);
        }
    } else if (tip_down && g_ts_down) {
        /* Finger moved while held down: cancel press highlight if dragged off target */
        if (g_ts_target != RX_HIT_NONE && hit != g_ts_target) {
            if (g_ts_target == RX_HIT_OEM_BACK) {
                pthread_mutex_lock(&g_mu);
                g_oem_pressed = 0;
                g_dirty = 1;
                pthread_cond_signal(&g_cv);
                pthread_mutex_unlock(&g_mu);
            } else if (g_ts_target >= 0) {
                pthread_mutex_lock(&g_mu);
                g_pressed = 0;
                g_long_press_fired = 0;
                g_dirty = 1;
                pthread_cond_signal(&g_cv);
                pthread_mutex_unlock(&g_mu);
            }
            g_ts_target = RX_HIT_NONE;
        }
    } else if (!tip_down && g_ts_down) {
        int tgt = g_ts_target;
        g_ts_down = 0;
        g_ts_target = RX_HIT_NONE;
        if (tgt == RX_HIT_OEM_BACK) {
            pthread_mutex_lock(&g_mu);
            g_oem_pressed = 0;
            g_dirty = 1;
            pthread_cond_signal(&g_cv);
            pthread_mutex_unlock(&g_mu);
            request_oem_ui("TOUCH OEM_BACK");
        } else if (tgt >= 0) {
            on_select_action(0, 1000, "TOUCH");
        }
    }
}

static void on_touchpad_event(const uint8_t *hid, size_t len) {
    /*
     * Apple CarPlay Indirect Touchpad (hidType 5):
     *   5-byte: [flags, x_lo, x_hi, y_lo, y_hi]
     *   6-byte: [flags, x_lo, x_hi, y_lo, y_hi, btn] OR [report_id, flags, x_lo, x_hi, y_lo, y_hi]
     *   7+ byte: similar (may include contact/pressure/click)
     */
    int off = 0;
    if (len >= 6 && hid[0] >= 0x08 && (hid[1] & 0xF8) == 0) {
        off = 1; /* Report ID prefix detected cleanly without colliding with bit2 click flags */
    }
    if ((size_t)(off + 5) > len) return;

    uint8_t flags = hid[off + 0];
    int finger = (flags & 0x01) ? 1 : 0;
    int click  = ((flags & 0x06) != 0) ? 1 : 0;
    if (!click && len > (size_t)(off + 5) && (hid[off + 5] & 0x01)) {
        click = 1;
    }

    int x = (int)((uint16_t)hid[off + 1] | ((uint16_t)hid[off + 2] << 8));
    int y = (int)((uint16_t)hid[off + 3] | ((uint16_t)hid[off + 4] << 8));
    int64_t now = now_mono_ms();

    /* Physical click takes highest priority (supports 1.2s hold for delete) */
    if (click != g_tp_click_down) {
        g_tp_click_down = click;
        if (click) g_tp_swiped = 1; /* suppress duplicate tap-to-click on release */
        on_select_action(click, 1200, "TOUCHPAD_CLICK");
    }

    if (finger && !g_tp_touching) {
        g_tp_touching = 1;
        g_tp_anchor_x = x;
        g_tp_anchor_y = y;
        g_tp_start_x = x;
        g_tp_start_y = y;
        g_tp_swiped = click ? 1 : 0;
        g_tp_down_ms = now;
        /* M2 fix: touchpad touch always cancels pending boot countdown (even on single card) */
        pthread_mutex_lock(&g_mu);
        if (g_autoconn_armed) {
            g_autoconn_armed = 0;
            g_boot_autoconn_done = 1;
            g_dirty = 1;
            pthread_cond_signal(&g_cv);
            mlog("AUTO_CONNECT: cancelled by TOUCHPAD touch");
        }
        pthread_mutex_unlock(&g_mu);
    } else if (finger && g_tp_touching && !g_tp_click_down) {
        int dy = y - g_tp_anchor_y;
        int dx = x - g_tp_anchor_x;
        const int STEP_TH = 120;
        if (dy >= STEP_TH) {
            g_tp_anchor_y = y;
            g_tp_anchor_x = x;
            g_tp_swiped = 1;
            on_nav_direction(+1, "TOUCHPAD");
        } else if (dy <= -STEP_TH) {
            g_tp_anchor_y = y;
            g_tp_anchor_x = x;
            g_tp_swiped = 1;
            on_nav_direction(-1, "TOUCHPAD");
        } else if (dx >= STEP_TH + 40 && abs(dy) < 60) {
            g_tp_anchor_x = x;
            g_tp_anchor_y = y;
            g_tp_swiped = 1;
            on_nav_direction(+1, "TOUCHPAD");
        } else if (dx <= -(STEP_TH + 40) && abs(dy) < 60) {
            g_tp_anchor_x = x;
            g_tp_anchor_y = y;
            g_tp_swiped = 1;
            on_nav_direction(-1, "TOUCHPAD");
        }
    } else if (!finger && g_tp_touching) {
        g_tp_touching = 0;
        int64_t dur = now - g_tp_down_ms;
        int move = abs(x - g_tp_start_x) + abs(y - g_tp_start_y);
        if (!g_tp_swiped && !g_tp_click_down && dur >= 15 && dur <= 320 && move < 55) {
            /* Clean quick tap on Remote Touch pad -> activate focused row */
            on_select_action(1, 1200, "TOUCHPAD_TAP");
            on_select_action(0, 1200, "TOUCHPAD_TAP");
        }
    }
}

static int my_sd_cmdHidMsgProcExt(void *dict, char *out_flag) {
    /* H1 fix: if custom menu failed-open at runtime, forward transparently to relocated stock cmdHidMsgProcExt */
    if (g_menu_failed) {
        return g_orig_cmd_hid ? g_orig_cmd_hid(dict, out_flag) : 0;
    }
    if (out_flag) *out_flag = 0;
    if (!dict || !g_screen_running) return 0;

    CFDictGetValFn  get_val  = (CFDictGetValFn)ADDR_SD_CF_DICT_GET_VAL;
    CFDictGetDataFn get_data = (CFDictGetDataFn)ADDR_SD_CF_DICT_GET_DATA;
    CFStrCmpFn      str_cmp  = (CFStrCmpFn)ADDR_SD_CF_STR_CMP;
    CFStrGetCStrFn  str_cstr = (CFStrGetCStrFn)ADDR_SD_CF_STR_GET_CSTR;

    const void *uuid = get_val(dict, (const void *)ADDR_SD_CFSTR_UUID);
    size_t len = 0;
    int err = 0;
    const uint8_t *hid = get_data(dict, (const void *)ADDR_SD_CFSTR_HID_REPORT, NULL, 0, &len, &err);
    if (!hid || len == 0) return 0;

    /* 1. Check if this HID report belongs to the direct touchscreen (matching libSdCarplay's ts_uuid_arr[]).
     * TODO(car-tune): Jolion is a direct touchscreen (hidType 4). The RX350 logic below is kept as-is.
     *   - ts_uuid_arr[] / ts_type_arr[] / touch_w_arr[] / touch_h_arr[] / is_scale_x/y[] are filled by the stock
     *     stack at run time from the head unit's HID descriptor, so they are NOT hardcoded here; confirm in
     *     /tmp/jolion_menu.log (HID_NON_TS / touch lines) that the screen is matched (ts_idx >= 0) and that taps
     *     land on the right row. If taps are offset, compare touch_w/h with 1920x720 and adjust the scaling below.
     *   - Expect ttype < 2 (5-byte [tip,x,y]) for a typical Android-style panel; the ==2 branches cover 5 / >=10 byte reports. */
    const void *const *ts_uuids = (const void *const *)ADDR_SD_TS_UUID_ARR;
    const int32_t *ts_types     = (const int32_t *)ADDR_SD_TS_TYPE_ARR;
    const int32_t *is_sx        = (const int32_t *)ADDR_SD_IS_SCALE_X;
    const int32_t *is_sy        = (const int32_t *)ADDR_SD_IS_SCALE_Y;
    const int16_t *tw_arr       = (const int16_t *)ADDR_SD_TOUCH_W_ARR;
    const int16_t *th_arr       = (const int16_t *)ADDR_SD_TOUCH_H_ARR;

    int ts_idx = -1;
    if (uuid) {
        for (int i = 0; i < 3; i++) {
            if (ts_uuids[i] && str_cmp(uuid, ts_uuids[i], 1) == 0) {
                ts_idx = i;
                break;
            }
        }
    }

    if (ts_idx >= 0) {
        int ttype = ts_types[ts_idx];
        int tip = 0, tx = 0, ty = 0;
        int valid = 0;

        /* L2 fix: strictly match stock ttype < 2 vs ttype == 2 rules */
        if (ttype < 2) {
            size_t eff_len = (len == 9 || len == 12) ? 5 : len;
            if (eff_len >= 5) {
                const uint8_t *end = hid + eff_len;
                tip = end[-5] ? 1 : 0;
                tx  = (int)((uint16_t)end[-4] | ((uint16_t)end[-3] << 8));
                ty  = (int)((uint16_t)end[-2] | ((uint16_t)end[-1] << 8));
                valid = 1;
            }
        } else if (ttype == 2 && len == 5) {
            tip = hid[0] ? 1 : 0;
            tx  = (int)((uint16_t)hid[1] | ((uint16_t)hid[2] << 8));
            ty  = (int)((uint16_t)hid[3] | ((uint16_t)hid[4] << 8));
            valid = 1;
        } else if (ttype == 2 && len >= 10) {
            tip = hid[1] ? 1 : 0;
            tx  = (int)((uint16_t)hid[2] | ((uint16_t)hid[3] << 8));
            ty  = (int)((uint16_t)hid[4] | ((uint16_t)hid[5] << 8));
            valid = 1;
        }

        if (valid) {
            if (is_sx[ts_idx] && tw_arr[ts_idx] > 0) tx = (tx * RX_W) / tw_arr[ts_idx];
            if (is_sy[ts_idx] && th_arr[ts_idx] > 0) ty = (ty * RX_H) / th_arr[ts_idx];
            /* L2 fix: match stock < 11 spurious corner noise filter */
            if (tx >= 11 && ty >= 11) {
                on_touchscreen_event(tip, tx, ty);
            } else if (!tip && g_ts_down) {
                on_touchscreen_event(0, tx, ty);
            }
        }
        return 0;
    }

    /* 2. Non-touchscreen HID (Remote Touch Touchpad hidType 5 / Knob+DPAD hidType 1 / Buttons hidType 7) */
    if (g_hid_diag_logged < 40) {
        g_hid_diag_logged++;
        char ubuf[40] = "?";
        if (uuid) {
            if (!str_cstr(uuid, ubuf, (long)sizeof(ubuf), 0x08000100u)) strcpy(ubuf, "?");
        }
        char hex[96];
        size_t pos = 0;
        size_t dump_n = len > 16 ? 16 : len;
        for (size_t i = 0; i < dump_n && pos + 4 < sizeof(hex); i++) {
            pos += (size_t)snprintf(hex + pos, sizeof(hex) - pos, "%02X ", hid[i]);
        }
        mlog("HID_NON_TS #%d uuid=[%.16s] len=%zu bytes=[%s]", g_hid_diag_logged, ubuf, len, hex);
    }

    /* M2 fix: restrict Knob/DPAD parsing to len 2..4 so 1-byte Telephony/Media (hidType 7) buttons never misfire! */
    if (len >= 2 && len <= 4) {
        /* Apple CarPlay HIDKnobFillReport: b0=(select|home<<1|back<<2), b1=x, b2=y, b3=wheel */
        int sel_down  = (hid[0] & 0x01) ? 1 : 0;
        int home_down = (hid[0] & 0x02) ? 1 : 0;
        int back_down = (hid[0] & 0x04) ? 1 : 0;

        int8_t d = 0;
        if (len == 2) {
            d = (int8_t)hid[1];
        } else if (len == 3) {
            int8_t d1 = (int8_t)hid[1];
            int8_t d2 = (int8_t)hid[2];
            d = (d2 != 0) ? d2 : d1;
        } else if (len == 4) {
            int8_t dw = (int8_t)hid[3];
            int8_t dy = (int8_t)hid[2];
            int8_t dx = (int8_t)hid[1];
            d = (dw != 0) ? dw : ((dy != 0) ? dy : dx);
        }

        if (d != 0 && !sel_down) {
            on_nav_direction(d > 0 ? 1 : -1, "KNOB");
        }
        if (sel_down != g_prev_knob_select) {
            g_prev_knob_select = sel_down;
            on_select_action(sel_down, 1200, "KNOB");
        }
        if (back_down != g_prev_knob_back) {
            g_prev_knob_back = back_down;
            if (!back_down) on_back_button("KNOB");
        }
        if (home_down != g_prev_knob_home) {
            g_prev_knob_home = home_down;
            if (!home_down) request_oem_ui("KNOB HOME");
        }
    } else if (len >= 5) {
        on_touchpad_event(hid, len);
    }

    return 0;
}

/*
 * Live CarPlay iOS device name capture (hooks AirPlayReceiverSessionStart at 0x00472b90):
 * Reads exact live clientName from inStartInfo[0] and clientDeviceID (48-bit MAC) at inSession+0xc0,
 * updating jolion_devices.txt authoritatively even if iOS BT Classic only advertised generic "iPhone".
 */
/*
 * Copy up to cap-1 bytes of a C string from an untrusted address without ever faulting:
 * each byte is probed through a pipe write (the kernel returns EFAULT instead of raising SIGSEGV).
 * Returns the length copied, or -1 if the first byte is unreadable.
 */
static int safe_copy_cstr(const void *src, char *dst, size_t cap) {
    int pfd[2];
    if (!src || cap < 2 || pipe(pfd) != 0) return -1;
    size_t n = 0;
    int ok = 1;
    while (n + 1 < cap) {
        char c;
        if (write(pfd[1], (const char *)src + n, 1) != 1) { ok = (n > 0); break; }
        if (read(pfd[0], &c, 1) != 1) { ok = (n > 0); break; }
        if (c == '\0') break;
        dst[n++] = c;
    }
    dst[n] = '\0';
    close(pfd[0]);
    close(pfd[1]);
    return ok ? (int)n : -1;
}

static int safe_copy_bytes(const void *src, void *dst, size_t n) {
    int pfd[2];
    if (!src || pipe(pfd) != 0) return -1;
    int ok = (n <= 64 && write(pfd[1], src, n) == (ssize_t)n && read(pfd[0], dst, n) == (ssize_t)n);
    close(pfd[0]);
    close(pfd[1]);
    return ok ? 0 : -1;
}

static int my_sd_AirPlayReceiverSessionStart(void *inSession, const void *inStartInfo) {
    if (inSession && inStartInfo) {
        uint64_t dev_id = 0;
        if (safe_copy_bytes((const uint8_t *)inSession + 0xc0, &dev_id, sizeof(dev_id)) != 0) {
            dev_id = 0; /* unreadable: fall back to the current BT MAC below */
        }
        /* TODO(car-tune): inStartInfo[0] == char *clientName is carried over from RX350 and unverified on this
         * pack; every dereference below is fault-proof so a wrong layout can only skip the name sync. */
        const char *client_name_ptr = NULL;
        char client_name_buf[96];
        const char *client_name = NULL;
        if (safe_copy_bytes(inStartInfo, &client_name_ptr, sizeof(client_name_ptr)) == 0 &&
            (uintptr_t)client_name_ptr >= 0x10000u &&
            safe_copy_cstr(client_name_ptr, client_name_buf, sizeof(client_name_buf)) > 0) {
            client_name = client_name_buf;
        }
        if (client_name && client_name[0]) {
            char mac12[13] = {0};
            if (dev_id != 0) {
                snprintf(mac12, sizeof(mac12), "%012llX",
                         (unsigned long long)(dev_id & 0xFFFFFFFFFFFFULL));
            } else {
                pthread_mutex_lock(&g_mu);
                snprintf(mac12, sizeof(mac12), "%s", g_cur_bt_mac);
                pthread_mutex_unlock(&g_mu);
            }
            if (strlen(mac12) == 12) {
                char clean[96];
                rx_clean_device_name(client_name, clean, sizeof(clean));
                if (clean[0]) {
                    mlog("AirPlay live name: mac=[%s] clientName=[%s]", mac12, clean);
                    upsert_saved_device_ex(mac12, PROTO_CP, clean, 1);
                    if (g_active) {
                        reload_menu_rows_safe();
                    }
                }
            }
        }
    }
    return g_orig_ap_start ? g_orig_ap_start(inSession, inStartInfo) : 0;
}

static int verify_trampoline_words(uintptr_t addr, const uint32_t exp[4], const char *label) {
    const uint32_t *fn = (const uint32_t *)addr;
    for (int i = 0; i < 4; i++) {
        if (fn[i] != exp[i]) {
            mlog("%s verify failed at 0x%08X+%d: got %08X want %08X",
                 label, (unsigned)addr, i * 4, fn[i], exp[i]);
            return -1;
        }
    }
    return 0;
}

static int install_trampoline(uintptr_t addr, void *target_fn, const char *label) {
    uint32_t *fn = (uint32_t *)addr;
    uintptr_t page = addr & ~(uintptr_t)4095u;
    if (mprotect((void *)page, 8192, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        mlog("%s mprotect failed: errno=%d", label, errno);
        return -1;
    }
    uint32_t target = (uint32_t)(uintptr_t)target_fn;
    fn[0] = 0x3c190000u | ((target >> 16) & 0xffffu); /* lui $t9, hi */
    fn[1] = 0x37390000u | (target & 0xffffu);         /* ori $t9, $t9, lo */
    fn[2] = 0x03200008u;                              /* jr  $t9 */
    fn[3] = 0x00000000u;                              /* nop */
    __builtin___clear_cache((char *)fn, (char *)fn + 16);
#ifdef SYS_cacheflush
    syscall(SYS_cacheflush, (void *)fn, 16, 3);
#endif
    (void)mprotect((void *)page, 8192, PROT_READ | PROT_EXEC);
    mlog("%s trampoline installed at 0x%08X -> %p", label, (unsigned)addr, target_fn);
    return 0;
}

/* Make the 8 KiB covering a hook site writable and back to R+X; no bytes are changed. */
static int probe_writable(uintptr_t addr, const char *label) {
    uintptr_t page = addr & ~(uintptr_t)4095u;
    if (mprotect((void *)page, 8192, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        mlog("%s writable pre-check failed: errno=%d", label, errno);
        return -1;
    }
    (void)mprotect((void *)page, 8192, PROT_READ | PROT_EXEC);
    return 0;
}

static int restore_site(uintptr_t addr, const uint32_t orig[4]) {
    uint32_t *fn = (uint32_t *)addr;
    if (memcmp(fn, orig, 16) == 0) return 0;
    uintptr_t page = addr & ~(uintptr_t)4095u;
    if (mprotect((void *)page, 8192, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        mlog("restore_site mprotect failed at 0x%08X: errno=%d", (unsigned)addr, errno);
        return -1;
    }
    memcpy(fn, orig, 16);
    __builtin___clear_cache((char *)fn, (char *)fn + 16);
#ifdef SYS_cacheflush
    syscall(SYS_cacheflush, (void *)fn, 16, 3);
#endif
    (void)mprotect((void *)page, 8192, PROT_READ | PROT_EXEC);
    mlog("restored original prologue at 0x%08X", (unsigned)addr);
    return 0;
}

/* ==================== On-Device libsdvenc (x264) 800x480 Encoder & Cache ==================== */

/* Converts the box [x0,x1) x [y0,y1); all four must be even */
static void rgba_to_i420_fast(const uint8_t *rgba,
                              uint8_t *y_dst, int y_stride,
                              uint8_t *u_dst, int u_stride,
                              uint8_t *v_dst, int v_stride,
                              int x0, int y0, int x1, int y1) {
    for (int y = y0; y < y1; y += 2) {
        const uint8_t *r0 = rgba + (size_t)y * RX_W * 4;
        const uint8_t *r1 = r0 + RX_W * 4;
        uint8_t *dy0 = y_dst + (size_t)y * (size_t)y_stride;
        uint8_t *dy1 = dy0 + y_stride;
        uint8_t *du  = u_dst + (size_t)(y >> 1) * (size_t)u_stride;
        uint8_t *dv  = v_dst + (size_t)(y >> 1) * (size_t)v_stride;
        for (int x = x0; x < x1; x += 2) {
            const uint8_t *p00 = r0 + x * 4;
            const uint8_t *p01 = p00 + 4;
            const uint8_t *p10 = r1 + x * 4;
            const uint8_t *p11 = p10 + 4;

            if (((p00[0] | p00[1] | p00[2] | p01[0] | p01[1] | p01[2] |
                  p10[0] | p10[1] | p10[2] | p11[0] | p11[1] | p11[2]) == 0)) {
                dy0[x] = 16; dy0[x + 1] = 16;
                dy1[x] = 16; dy1[x + 1] = 16;
                du[x >> 1] = 128;
                dv[x >> 1] = 128;
                continue;
            }

            int r00 = p00[0], g00 = p00[1], b00 = p00[2];
            int r01 = p01[0], g01 = p01[1], b01 = p01[2];
            int r10 = p10[0], g10 = p10[1], b10 = p10[2];
            int r11 = p11[0], g11 = p11[1], b11 = p11[2];

            dy0[x]     = (uint8_t)(((66 * r00 + 129 * g00 + 25 * b00 + 128) >> 8) + 16);
            dy0[x + 1] = (uint8_t)(((66 * r01 + 129 * g01 + 25 * b01 + 128) >> 8) + 16);
            dy1[x]     = (uint8_t)(((66 * r10 + 129 * g10 + 25 * b10 + 128) >> 8) + 16);
            dy1[x + 1] = (uint8_t)(((66 * r11 + 129 * g11 + 25 * b11 + 128) >> 8) + 16);

            int ar = (r00 + r01 + r10 + r11 + 2) >> 2;
            int ag = (g00 + g01 + g10 + g11 + 2) >> 2;
            int ab = (b00 + b01 + b10 + b11 + 2) >> 2;
            int u = ((-38 * ar - 74 * ag + 112 * ab + 128) >> 8) + 128;
            int v = ((112 * ar - 94 * ag - 18 * ab + 128) >> 8) + 128;
            du[x >> 1] = (uint8_t)(u < 0 ? 0 : (u > 255 ? 255 : u));
            dv[x >> 1] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
        }
    }
}

int g2d_RGB32ToYUV420Ext(void) { return -1; }

/* apply_patch=0 only checks that the encoder is the expected one; 1 also switches it to Baseline. */
static int rx_preflight_libsdvenc_ex(int apply_patch) {
    if (!g_venc_dl) {
        g_venc_dl = dlopen("/usr/lib/libsdvenc.so", RTLD_LAZY | RTLD_LOCAL);
        if (!g_venc_dl) {
            mlog("RX preflight: dlopen libsdvenc.so failed: %s", dlerror());
            return -1;
        }
        g_venc_new     = (VencNewFn)dlsym(g_venc_dl, "h264_soft_new_video_encoder_handle");
        g_venc_destroy = (VencDestroyFn)dlsym(g_venc_dl, "h264_soft_destroy_video_encoder_handle");
        g_x264_encode  = (X264EncodeFn)dlsym(g_venc_dl, "x264_encoder_encode");
        if (!g_venc_new || !g_x264_encode) {
            mlog("RX preflight: missing libsdvenc symbols");
            return -1;
        }
    }
    uint32_t *prof_insn = (uint32_t *)((uintptr_t)g_venc_new + VENC_PROFILE_INSN_OFF);
    if (*prof_insn == VENC_PROFILE_HIGH_INSN) {
        if (!apply_patch) return 0;
        uintptr_t page = (uintptr_t)prof_insn & ~(uintptr_t)4095u;
        if (mprotect((void *)page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
            mlog("RX preflight: mprotect libsdvenc failed errno=%d", errno);
            return -1;
        }
        *prof_insn = VENC_PROFILE_BASELINE_INSN;
        __builtin___clear_cache((char *)prof_insn, (char *)prof_insn + 4);
#ifdef SYS_cacheflush
        syscall(SYS_cacheflush, (void *)prof_insn, 4, 3);
#endif
        (void)mprotect((void *)page, 4096, PROT_READ | PROT_EXEC);
        mlog("RX preflight: patched libsdvenc x264 profile 'high' -> 'baseline'");
    } else if (*prof_insn != VENC_PROFILE_BASELINE_INSN) {
        mlog("RX preflight: unexpected libsdvenc profile insn 0x%08x -> aborting!", *prof_insn);
        return -1;
    }
    return 0;
}
static int rx_preflight_libsdvenc(void) {
    return rx_preflight_libsdvenc_ex(1);
}

static void rx_encoder_release_idle_ram(void) {
    g_spin.valid = 0;
    if (g_venc_ctx) {
        if (g_venc_destroy) g_venc_destroy(g_venc_ctx);
        g_venc_ctx = NULL;
    }
    if (g_canvas) {
        free(g_canvas);
        g_canvas = NULL;
    }
}

static int rx_encoder_init(void) {
    if (!g_res_loaded) {
        if (rx_load_resources(&g_res, ASSETS_PATH, FONT_PATH) != 0) {
            mlog("RX init: failed to load %s / %s", ASSETS_PATH, FONT_PATH);
            return -1;
        }
        g_res_loaded = 1;
    }
    if (rx_preflight_libsdvenc() != 0) return -1;
    if (!g_canvas) {
        g_canvas = (uint8_t *)malloc((size_t)RX_W * RX_H * 4);
        if (!g_canvas) return -1;
    }
    if (!g_venc_ctx) {
        g_venc_ctx = g_venc_new(RX_W, RX_H, RX_W, RX_H);
        if (!g_venc_ctx) {
            mlog("RX init: h264_soft_new_video_encoder_handle failed");
            return -1;
        }
        uint8_t *s0 = (uint8_t *)g_venc_ctx;
        uint8_t *sps = *(uint8_t **)(s0 + 1264);
        int      sps_len = *(int *)(s0 + 1268);
        if (!sps || sps_len <= 0 || sps_len > 4096) {
            mlog("RX init: invalid SPS/PPS ptr=%p len=%d", (void *)sps, sps_len);
            rx_encoder_release_idle_ram();
            return -1;
        }
        free(g_sps_pps);
        g_sps_pps = (uint8_t *)malloc((size_t)sps_len);
        if (!g_sps_pps) {
            rx_encoder_release_idle_ram();
            return -1;
        }
        memcpy(g_sps_pps, sps, (size_t)sps_len);
        g_sps_pps_len = sps_len;
        mlog("RX 1920x720 encoder ready: SPS+PPS=%d bytes", g_sps_pps_len);
    }
    return 0;
}

static uint32_t make_frame_key(int cp_only, int focus, int pressed, int oem_pressed,
                               int spinner_row, int spinner_phase, int pairing,
                               int timeout_row, int delete_row, int status) {
    return ((uint32_t)(focus & 7) << 0) |
           ((uint32_t)(pressed & 1) << 3) |
           ((uint32_t)((spinner_row + 1) & 7) << 4) |
           ((uint32_t)(spinner_phase & 15) << 8) |
           ((uint32_t)(pairing & 1) << 12) |
           ((uint32_t)((timeout_row + 1) & 7) << 13) |
           ((uint32_t)((delete_row + 1) & 7) << 16) |
           ((uint32_t)(oem_pressed & 1) << 20) |
           ((uint32_t)(cp_only & 1) << 21) |
           ((uint32_t)(spinner_row >= 0 ? (status & 3) : 0) << 22);
}

static void clear_frame_cache(void) {
    g_spin.valid = 0;
    for (int i = 0; i < g_cache_count; i++) {
        free(g_cache[i].data);
        g_cache[i].data = NULL;
        g_cache[i].len = 0;
        g_cache[i].key = 0;
    }
    g_cache_count = 0;
    g_cache_next_evict = 0;
    free(g_countdown_frame.data);
    g_countdown_frame.data = NULL;
    g_countdown_frame.len = 0;
    g_countdown_frame.key = 0;
}

static const CachedFrame *get_or_encode_frame(int single_card, const MenuRow *rows, int row_count,
                                              int focus, int pressed, int oem_pressed,
                                              int spinner_row, int spinner_phase,
                                              int pairing, int timeout_row, int delete_row,
                                              int countdown_sec, int countdown_total, int status) {
    uint32_t key = make_frame_key(single_card, focus, pressed, oem_pressed, spinner_row, spinner_phase,
                                  pairing, timeout_row, delete_row, status);
    int is_cd = (countdown_sec > 0 && countdown_total > 0 &&
                 spinner_row < 0 && delete_row < 0 && timeout_row < 0);
    uint32_t cd_key = 0;
    if (is_cd) {
        cd_key = key ^ ((uint32_t)(countdown_sec & 0x3F) << 22) ^ ((uint32_t)(countdown_total & 0xF) << 28);
        if (g_countdown_frame.key == cd_key && g_countdown_frame.data && g_countdown_frame.len > 0) {
            return &g_countdown_frame;
        }
    } else {
        for (int i = 0; i < g_cache_count; i++) {
            if (g_cache[i].key == key && g_cache[i].data && g_cache[i].len > 0) {
                return &g_cache[i];
            }
        }
    }

    if ((!g_venc_ctx || !g_canvas) && rx_encoder_init() != 0) return NULL;
    if (!g_venc_ctx || !g_canvas) return NULL;
    int64_t t0 = now_mono_ms();

    /* Same frame as last time except for the spinner position: restore the box under it instead of redrawing it all */
    uint32_t sig = key & ~((uint32_t)15 << 8);
    int step_only = (spinner_row >= 0 && g_spin.valid && g_spin.sig == sig);
    g_spin.valid = 0;
    if (step_only) {
        for (int y = 0; y < SPIN_BOX; y++) {
            memcpy(g_canvas + ((size_t)(g_spin.y + y) * RX_W + (size_t)g_spin.x) * 4,
                   g_spin.bg + y * SPIN_BOX * 4, SPIN_BOX * 4);
        }
    } else if (single_card) {
        rx_render_cp_launch(g_canvas, &g_res, pressed, oem_pressed,
                            spinner_row >= 0 ? 1 : 0, status,
                            is_cd ? countdown_sec : 0, is_cd ? countdown_total : 0);
    } else {
        rx_render_frame(g_canvas, &g_res, rows, row_count,
                        focus, pressed, oem_pressed, spinner_row, status,
                        pairing, timeout_row, delete_row,
                        is_cd ? countdown_sec : 0, is_cd ? countdown_total : 0);
    }
    if (spinner_row >= 0) {
        float sx = RX_CP_SPIN_X, sy = RX_CP_SPIN_Y;
        if (!single_card) rx_spinner_center(rows, row_count, spinner_row, &sx, &sy);
        if (!step_only) {
            g_spin.x = ((int)sx - SPIN_BOX / 2) & ~1;
            g_spin.y = ((int)sy - SPIN_BOX / 2) & ~1;
            for (int y = 0; y < SPIN_BOX; y++) {
                memcpy(g_spin.bg + y * SPIN_BOX * 4,
                       g_canvas + ((size_t)(g_spin.y + y) * RX_W + (size_t)g_spin.x) * 4, SPIN_BOX * 4);
            }
        }
        rx_draw_spinner(g_canvas, sx, sy, spinner_phase, (single_card || spinner_row == focus) ? 0.92f : 0.55f);
    }

    uint8_t *s0 = (uint8_t *)g_venc_ctx;
    void    *x264_h = *(void **)(s0 + 1260);
    uint8_t *pic_in = s0 + 864;
    int      y_stride = *(int *)(pic_in + 44);
    int      u_stride = *(int *)(pic_in + 48);
    int      v_stride = *(int *)(pic_in + 52);
    uint8_t *y_plane  = *(uint8_t **)(pic_in + 60);
    uint8_t *u_plane  = *(uint8_t **)(pic_in + 64);
    uint8_t *v_plane  = *(uint8_t **)(pic_in + 68);
    if (!x264_h || !y_plane || !u_plane || !v_plane) return NULL;

    if (step_only) {
        rgba_to_i420_fast(g_canvas, y_plane, y_stride, u_plane, u_stride, v_plane, v_stride,
                          g_spin.x, g_spin.y, g_spin.x + SPIN_BOX, g_spin.y + SPIN_BOX);
    } else {
        rgba_to_i420_fast(g_canvas, y_plane, y_stride, u_plane, u_stride, v_plane, v_stride, 0, 0, RX_W, RX_H);
    }
    if (spinner_row >= 0) {
        g_spin.sig = sig;
        g_spin.valid = 1;
    }
    int64_t t_draw = now_mono_ms();

    *(int *)(pic_in + 0) = 1; /* X264_TYPE_IDR */
    int64_t *pts_ptr = (int64_t *)(pic_in + 16);
    (*pts_ptr)++;

    uint8_t *nals = NULL;
    int i_nal = 0;
    uint8_t pic_out_buf[512];
    memset(pic_out_buf, 0, sizeof(pic_out_buf));

    int enc_bytes = g_x264_encode(x264_h, (void **)&nals, &i_nal, pic_in, pic_out_buf);
    if (enc_bytes <= 0 || !nals || i_nal <= 0) {
        mlog("RX encode failed: ret=%d i_nal=%d", enc_bytes, i_nal);
        return NULL;
    }

    const uint8_t *best_data = NULL;
    int best_len = 0;
    for (int k = 0; k < i_nal; k++) {
        uint8_t *nal = nals + k * 32;
        int ntype = *(int *)(nal + 4);
        int nlen  = *(int *)(nal + 20);
        uint8_t *ndata = *(uint8_t **)(nal + 24);
        if (ntype == 5 && ndata && nlen > 0) {
            best_data = ndata;
            best_len = nlen;
            break;
        }
    }
    if (!best_data || best_len <= 0) {
        mlog("RX encode: no IDR NAL found (i_nal=%d)", i_nal);
        return NULL;
    }

    const uint8_t *nal_body = best_data;
    int nal_body_len = best_len;
    if (nal_body_len >= 4 && nal_body[0] == 0 && nal_body[1] == 0 && nal_body[2] == 0 && nal_body[3] == 1) {
        nal_body += 4;
        nal_body_len -= 4;
    } else if (nal_body_len >= 3 && nal_body[0] == 0 && nal_body[1] == 0 && nal_body[2] == 1) {
        nal_body += 3;
        nal_body_len -= 3;
    }

    int final_len = nal_body_len + 4;
    uint8_t *copy = (uint8_t *)malloc((size_t)final_len);
    if (!copy) return NULL;
    copy[0] = 0; copy[1] = 0; copy[2] = 0; copy[3] = 1;
    memcpy(copy + 4, nal_body, (size_t)nal_body_len);
    g_last_encode_ms = now_mono_ms();

    if (is_cd) {
        free(g_countdown_frame.data);
        g_countdown_frame.key  = cd_key;
        g_countdown_frame.data = copy;
        g_countdown_frame.len  = final_len;
        return &g_countdown_frame;
    }

    int slot;
    if (g_cache_count < FRAME_CACHE_CAP) {
        slot = g_cache_count++;
    } else {
        const int pin = 6;
        if (g_cache_next_evict < pin) g_cache_next_evict = pin;
        slot = g_cache_next_evict;
        g_cache_next_evict = pin + ((g_cache_next_evict - pin + 1) % (FRAME_CACHE_CAP - pin));
        free(g_cache[slot].data);
    }
    g_cache[slot].key  = key;
    g_cache[slot].data = copy;
    g_cache[slot].len  = final_len;

    static int logged = 0;
    if (logged < 40) {
        logged++;
        mlog("RX frame #%d (key=0x%x): %d bytes, draw %lldms%s + encode %lldms",
             g_cache_count, key, final_len, (long long)(t_draw - t0), step_only ? " (spinner only)" : "",
             (long long)(now_mono_ms() - t_draw));
    }
    return &g_cache[slot];
}

static int frame_is_cached(uint32_t key) {
    for (int i = 0; i < g_cache_count; i++) {
        if (g_cache[i].key == key && g_cache[i].data) return 1;
    }
    return 0;
}

/* Drops frames that only a finished connect attempt, timeout or delete prompt needed (status, timeout row, delete row and
 * emblem press bits of make_frame_key), so they cannot crowd out the pre-encoded ones. */
static void drop_transient_frames(void) {
    const uint32_t transient = (3u << 22) | (7u << 13) | (7u << 16) | (1u << 20);
    int n = 0;
    for (int i = 0; i < g_cache_count; i++) {
        if (g_cache[i].key & transient) {
            free(g_cache[i].data);
        } else {
            g_cache[n++] = g_cache[i];
        }
    }
    for (int i = n; i < g_cache_count; i++) memset(&g_cache[i], 0, sizeof(g_cache[i]));
    g_cache_count = n;
    g_cache_next_evict = 0;
}

/* While the menu is idle, encodes one frame that a tap would need next: pressed rows first, then the first
 * "Connecting" frame of every row, then the rest of each spinner. Returns 1 if it did work, 0 when all is ready. */
static int prewarm_next_frame(const MenuRow *rows, int row_count) {
    if (g_cache_count >= FRAME_PREWARM_MAX) drop_transient_frames();
    if (g_cache_count >= FRAME_PREWARM_MAX) return 0;
    for (int pass = 0; pass < 2 + 5; pass++) {
        for (int i = 0; i < row_count; i++) {
            int pressed = (pass == 0);
            int spin = pressed ? -1 : i;
            int phase = pass >= 2 ? (pass - 1) * 2 : 0;
            int pairing = (!pressed && rows[i].kind == ROW_ADD_NEW) ? 1 : 0;
            if (frame_is_cached(make_frame_key(0, i, pressed, 0, spin, phase, pairing, -1, -1, 0))) continue;
            return get_or_encode_frame(0, rows, row_count, i, pressed, 0, spin, phase, pairing, -1, -1, 0, 0, 0) != NULL;
        }
    }
    return 0;
}

/* ==================== ScreenRecord Override ==================== */

#define CUSTOM_SR_MAGIC 0x52585352u

typedef struct {
    uint32_t magic;
    void *cb;
    int width;
    int height;
    int fps;
    volatile int stop;
    pthread_t th;
    int is_custom;
} CustomScreenPriv;

static uint8_t *ensure_tx_buf(size_t need) {
    size_t want = need + 160;
    if (want <= g_tx_cap && g_tx_buf) return g_tx_buf;
    uint8_t *nb = (uint8_t *)realloc(g_tx_buf, want);
    if (!nb) return NULL;
    g_tx_buf = nb;
    g_tx_cap = want;
    return g_tx_buf;
}

static void send_h264_buf(void *cb, const uint8_t *data, int len, int is_sps_pps) {
    if (!cb || !data || len <= 0) return;
    void **vtable = *(void ***)cb;
    ScreenCallbackFn fn = (ScreenCallbackFn)vtable[0];
    uint8_t *tmp = ensure_tx_buf((size_t)len);
    if (!tmp) return;
    memcpy(tmp, data, (size_t)len);
    memset(tmp + len, 0, 128);
    fn(cb, tmp, len, is_sps_pps);
}

static void sleep_monotonic_interruptible(int wait_ms, volatile int *stop_flag, int allow_dirty_wake) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec += wait_ms / 1000;
    ts.tv_nsec += (wait_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&g_mu);
    while (!(*stop_flag)) {
        if (allow_dirty_wake && g_dirty) break;
        int rc = pthread_cond_timedwait(&g_cv, &g_mu, &ts);
        if (rc != 0) break;
    }
    pthread_mutex_unlock(&g_mu);
}

static void *menu_render_thread(void *arg) {
    CustomScreenPriv *p = (CustomScreenPriv *)arg;
    mlog("ScreenRecord Jolion thread started (%dx%d @ %dfps, rows=%d)",
         p->width, p->height, p->fps, g_row_count);
    g_screen_running = 1;
    g_initial_force_done = 1;

    if (!g_sps_pps && rx_encoder_init() != 0) {
        /* H1 fix: never mutate g_active (dtor still identifies our CustomScreenPriv cleanly via magic!) */
        mlog("ScreenRecord Jolion: runtime rx_encoder_init failed -> FAIL-OPEN unlocking BT!");
        set_bt_idle_flag(0);
        g_menu_failed = 1;
        g_state = ST_IDLE;
        g_screen_running = 0;
        send_bt_raw("AT#P1\r\n");
        return NULL;
    }

    MenuRow local_rows[MAX_MENU_ROWS];
    int local_row_count = 0;
    uint32_t local_ver = 0;
    int init_sel = 0;

    int single_card = 0;
    int trigger_cp_immediate = 0;
    int init_cd_sec = 0;
    int init_cd_total = 0;

    pthread_mutex_lock(&g_mu);
    memcpy(local_rows, g_rows, sizeof(local_rows));
    local_row_count = g_row_count;
    local_ver = g_rows_version;
    init_sel = g_selected;
    single_card = g_cp_only_single_card;
    if (!g_boot_autoconn_done) {
        int64_t now_boot = now_mono_ms();
        /* M4 fix: boot auto-connect only applies within 90s of cold boot */
        if (g_boot_init_ms > 0 && (now_boot - g_boot_init_ms) > 90000) {
            g_boot_autoconn_done = 1;
        } else if (single_card) {
            if (g_autoconn_delay_s > 0) {
                if (!g_autoconn_armed) {
                    g_autoconn_armed = 1;
                    g_autoconn_start_ms = now_boot;
                    mlog("CP_ONLY (0-iPhone fallback): boot delay armed (%ds)", g_autoconn_delay_s);
                }
            } else {
                g_boot_autoconn_done = 1;
                trigger_cp_immediate = 1;
            }
        } else if (g_autoconn_delay_s > 0) {
            if (g_row_count > 0 &&
                (g_rows[0].kind == ROW_DEVICE_CP || g_rows[0].kind == ROW_DEVICE_AA)) {
                if (!g_autoconn_armed) {
                    g_autoconn_armed = 1;
                    g_autoconn_start_ms = now_boot;
                    mlog("AUTO_CONNECT: armed for Row 0 [%s] (%s) in %ds",
                         g_rows[0].name, g_rows[0].mac, g_autoconn_delay_s);
                }
            } else {
                /* M4 fix: empty DB at boot -> do not arm later mid-drive */
                g_boot_autoconn_done = 1;
            }
        } else {
            g_boot_autoconn_done = 1;
        }
    }
    if (g_autoconn_armed && g_state == ST_IDLE && g_autoconn_delay_s > 0) {
        int64_t rem_ms = (int64_t)g_autoconn_delay_s * 1000LL - (now_mono_ms() - g_autoconn_start_ms);
        if (rem_ms > 0) {
            init_cd_sec = (int)((rem_ms + 999) / 1000);
            if (init_cd_sec > g_autoconn_delay_s) init_cd_sec = g_autoconn_delay_s;
            init_cd_total = g_autoconn_delay_s;
        }
    }
    pthread_mutex_unlock(&g_mu);

    if (trigger_cp_immediate) {
        trigger_cp_only_connect(0, "BOOT");
    }

    if (local_ver != g_cache_rows_version) {
        clear_frame_cache();
        g_cache_rows_version = local_ver;
    }

    /* TODO(car-tune): special_count=1 (SPS+PPS once, IDR-only) is a Toyota/Lexus requirement carried over from RX350.
     * It is believed harmless on Jolion but unverified: if the head unit shows a black screen, try resending SPS+PPS
     * before every IDR. Also confirm the car negotiates 1920x720 and accepts Baseline profile (see rx_preflight_libsdvenc). */
    /* special_count=1: send AVCC SPS+PPS ONCE at stream start, then IDR slices only! */
    send_h264_buf(p->cb, g_sps_pps, g_sps_pps_len, 1);
    int init_spin = (single_card && (g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING)) ? 0 : -1;
    const CachedFrame *f0 = get_or_encode_frame(single_card, local_rows, local_row_count,
                                                init_sel, 0, 0, init_spin, 0, 0, -1, -1,
                                                init_cd_sec, init_cd_total, 0);
    if (f0) send_h264_buf(p->cb, f0->data, f0->len, 0);
    int64_t last_send_ms = now_mono_ms();

    /* Gently pre-warm idle focus frames (including Row 0 idle for 0ms countdown cancel!) */
    if (!single_card) {
        for (int i = 0; i < local_row_count && !p->stop; i++) {
            if (i != init_sel || init_cd_sec > 0) {
                usleep(60000);
                if (!p->stop && g_rows_version == local_ver) {
                    (void)get_or_encode_frame(0, local_rows, local_row_count, i, 0, 0, -1, 0, 0, -1, -1, 0, 0, 0);
                }
            }
        }
    }

    int spinner_idx = 0;

    while (!p->stop) {
        int focus, pressed, oem_pressed, active_row, pairing, timeout_row, delete_row, holding_del_cand, wait_ms;
        int stop_bt_for_del = 0;
        int autoconn_active = 0;
        int fire_cp_autoconn = 0;
        uint32_t fire_cp_gen = 0;
        int cd_sec = 0, cd_total = 0;
        int status = RX_ST_CONNECTING;
        int prewarm_ok = 0;
        CommitArgs *auto_ca = NULL;

        pthread_mutex_lock(&g_mu);
        int64_t now = now_mono_ms();
        single_card = g_cp_only_single_card;

        /* Initial-boot delayed auto-connect check */
        if (g_autoconn_armed && g_state == ST_IDLE) {
            int64_t rem_ms = (int64_t)g_autoconn_delay_s * 1000LL - (now - g_autoconn_start_ms);
            if (rem_ms <= 0) {
                g_autoconn_armed = 0;
                g_boot_autoconn_done = 1;
                if (single_card) {
                    fire_cp_autoconn = 1;
                    fire_cp_gen = g_commit_gen;
                } else if (g_row_count > 0 &&
                           (g_rows[0].kind == ROW_DEVICE_CP || g_rows[0].kind == ROW_DEVICE_AA)) {
                    const MenuRow *row = &g_rows[0];
                    g_live_session_started = 0; /* H1 fix */
                    g_pairing_accepted_mac[0] = '\0';
                    g_selected = 0;
                    g_pressed = 0;
                    g_timeout_row = -1;
                    g_delete_row = -1;
                    g_active_row = 0;
                    g_commit_gen++;
                    g_block_cur_bt = 0;
                    g_state = ST_CONNECTING_DEV;
                    snprintf(g_target_mac, sizeof(g_target_mac), "%s", row->mac);
                    g_target_proto = (row->kind == ROW_DEVICE_CP) ? PROTO_CP : PROTO_AA;
                    auto_ca = (CommitArgs *)calloc(1, sizeof(CommitArgs));
                    if (auto_ca) {
                        auto_ca->row_idx = 0;
                        auto_ca->row_kind = row->kind;
                        snprintf(auto_ca->mac, sizeof(auto_ca->mac), "%s", row->mac);
                        auto_ca->gen = g_commit_gen;
                    }
                    g_dirty = 1;
                    mlog("AUTO_CONNECT: firing Row 0 [%s] (%s) after %ds (gen=%u)",
                         row->name, row->mac, g_autoconn_delay_s, g_commit_gen);
                }
            } else {
                autoconn_active = 1;
                cd_sec = (int)((rem_ms + 999) / 1000);
                if (cd_sec > g_autoconn_delay_s) cd_sec = g_autoconn_delay_s;
                cd_total = g_autoconn_delay_s;
            }
        }

        /* Long-press detection (1.0s touch / 1.2s touchpad) for inline delete confirmation */
        if (!single_card && g_pressed && !g_long_press_fired && g_state != ST_DELETE_CONFIRM) {
            int sel = g_selected;
            if (sel >= 0 && sel < g_row_count &&
                (g_rows[sel].kind == ROW_DEVICE_CP || g_rows[sel].kind == ROW_DEVICE_AA)) {
                if (now - g_press_down_ms >= g_press_hold_threshold_ms) {
                    g_long_press_fired = 1;
                    g_pressed = 0;
                    if (g_state != ST_IDLE) {
                        g_live_session_started = 0; /* H1 fix */
                        g_pairing_accepted_mac[0] = '\0';
                        g_commit_gen++;
                        g_active_row = -1;
                        g_target_mac[0] = '\0';
                        g_target_proto = PROTO_ANY;
                        stop_bt_for_del = 1;
                    }
                    g_state = ST_DELETE_CONFIRM;
                    g_delete_row = sel;
                    snprintf(g_delete_mac, sizeof(g_delete_mac), "%s", g_rows[sel].mac);
                    g_delete_until_ms = now + 5000;
                    g_timeout_row = -1;
                    g_dirty = 1;
                }
            }
        }

        if (g_state == ST_DELETE_CONFIRM && now >= g_delete_until_ms) {
            g_state = ST_IDLE;
            g_delete_row = -1;
            g_delete_mac[0] = '\0';
            g_dirty = 1;
        }
        if (g_timeout_row >= 0 && now >= g_timeout_until_ms) {
            g_timeout_row = -1;
        }

        memcpy(local_rows, g_rows, sizeof(local_rows));
        local_row_count = g_row_count;
        local_ver = g_rows_version;

        focus       = single_card ? 0 : g_selected;
        pressed     = g_pressed;
        oem_pressed = g_oem_pressed;
        active_row  = single_card
                          ? ((g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING) ? 0 : -1)
                          : ((g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING) ? g_active_row : -1);
        pairing     = (g_state == ST_PAIRING) ? 1 : 0;
        if (active_row >= 0) {
            if (g_aa_switch_on && g_aa_switch_gen == g_commit_gen) {
                status = RX_ST_START_AA;
            } else if (g_live_session_started) {
                status = RX_ST_START_CP;
            } else if (g_cur_bt_mac[0] && !g_block_cur_bt &&
                       (!g_target_mac[0] || strcasecmp(g_cur_bt_mac, g_target_mac) == 0)) {
                status = RX_ST_PHONE;
            }
        }
        prewarm_ok  = (!single_card && g_state == ST_IDLE && !g_pressed && !g_oem_pressed && !autoconn_active);
        timeout_row = single_card ? -1 : g_timeout_row;
        delete_row  = (!single_card && g_state == ST_DELETE_CONFIRM) ? g_delete_row : -1;
        holding_del_cand = (!single_card && g_pressed && !g_long_press_fired && g_state != ST_DELETE_CONFIRM &&
                            focus >= 0 && focus < local_row_count &&
                            (local_rows[focus].kind == ROW_DEVICE_CP || local_rows[focus].kind == ROW_DEVICE_AA));
        g_dirty     = 0;
        pthread_mutex_unlock(&g_mu);

        if (fire_cp_autoconn && !p->stop && g_commit_gen == fire_cp_gen) {
            trigger_cp_only_connect(0, "BOOT_DELAY");
            active_row = 0;
            cd_sec = 0;
            cd_total = 0;
        }
        if (auto_ca) {
            if (spawn_detached_small(commit_worker, auto_ca) != 0) {
                free(auto_ca);
            }
        }

        if (stop_bt_for_del) {
            set_bt_idle_flag(1);
            unlink(TARGET_MAC_PATH);
            send_bt_raw("AT#CD\r\n");
            send_bt_raw("AT#P0\r\n");
            g_bt_opened = 0;
        }

        if (local_ver != g_cache_rows_version) {
            clear_frame_cache();
            g_cache_rows_version = local_ver;
        }

        int phase = 0;
        if (holding_del_cand) {
            wait_ms = 60;
        } else if (active_row >= 0) {
            phase = (spinner_idx % 6) * 2;
            spinner_idx++;
            wait_ms = 110;
        } else if (delete_row >= 0) {
            wait_ms = 250;
        } else {
            wait_ms = (timeout_row >= 0) ? 350 : (autoconn_active ? 200 : 1000);
        }

        const CachedFrame *fr = get_or_encode_frame(single_card, local_rows, local_row_count,
                                                    focus, pressed, oem_pressed, active_row, phase,
                                                    pairing, timeout_row, delete_row,
                                                    cd_sec, cd_total, status);

        int64_t elapsed = now_mono_ms() - last_send_ms;
        if (elapsed < 33 && !p->stop) {
            usleep((useconds_t)(33 - elapsed) * 1000u);
        }

        if (fr && !p->stop) {
            send_h264_buf(p->cb, fr->data, fr->len, 0);
            last_send_ms = now_mono_ms();
        }

        if (!p->stop && active_row < 0 && delete_row < 0 && !pressed && !oem_pressed && g_venc_ctx &&
            (now_mono_ms() - g_last_encode_ms >= 12000)) {
            rx_encoder_release_idle_ram();
            mlog("ScreenRecord Jolion: released idle x264+canvas RAM (12s idle)");
        }

        if (!p->stop && prewarm_ok && !g_dirty && prewarm_next_frame(local_rows, local_row_count)) {
            wait_ms = 20;
        }

        if (!p->stop) {
            sleep_monotonic_interruptible(wait_ms, &p->stop, 1);
        }
    }

    g_screen_running = 0;
    mlog("ScreenRecord Jolion thread stopped");
    return NULL;
}

typedef void (*RealSRInitFn)(void *self, void *cb, int w, int h, int fps);
typedef void (*RealSRDtorFn)(void *self);
typedef void (*RealSRResetFpsFn)(void *self, int fps);

#define MAX_CUSTOM_SRS 8
static CustomScreenPriv *g_active_sr = NULL;
static CustomScreenPriv *g_custom_srs[MAX_CUSTOM_SRS];

static void register_custom_sr_locked(CustomScreenPriv *p) {
    for (int i = 0; i < MAX_CUSTOM_SRS; i++) {
        if (g_custom_srs[i] == NULL) {
            g_custom_srs[i] = p;
            return;
        }
    }
}

static int unregister_custom_sr_locked(CustomScreenPriv *p) {
    for (int i = 0; i < MAX_CUSTOM_SRS; i++) {
        if (g_custom_srs[i] == p) {
            g_custom_srs[i] = NULL;
            return 1;
        }
    }
    return 0;
}

static void stop_custom_sr_locked(CustomScreenPriv *p) {
    if (!p || !p->is_custom) return;
    pthread_mutex_lock(&g_mu);
    /* M4 fix: leaving menu screen (OEM MENU/MAP/reverse cam) cancels pending boot auto-connect */
    if (g_autoconn_armed) {
        g_autoconn_armed = 0;
        g_boot_autoconn_done = 1;
        mlog("AUTO_CONNECT: cancelled on screen exit");
    }
    p->stop = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    pthread_join(p->th, NULL);
    p->is_custom = 0;
    if (g_active_sr == p) g_active_sr = NULL;
    rx_encoder_release_idle_ram();
}

static void custom_sr_init(void *self, void *cb, int w, int h, int fps) {
    if (!g_active || g_menu_failed) {
        RealSRInitFn real_fn = (RealSRInitFn)dlsym(RTLD_NEXT, "_ZN12ScreenRecordC1EP22IScreenRecordCallbacksiii");
        if (real_fn) real_fn(self, cb, w, h, fps);
        return;
    }
    ensure_cond_monotonic();
    reload_menu_rows_safe();

    /* H1 fix: initialize encoder synchronously BEFORE allocating CustomScreenPriv so failure falls back cleanly to stock ScreenRecord! */
    if (!g_sps_pps && rx_encoder_init() != 0) {
        mlog("ScreenRecord Jolion: synchronous rx_encoder_init failed -> clean fallback to stock ScreenRecord!");
        g_menu_failed = 1;
        set_bt_idle_flag(0);
        send_bt_raw("AT#P1\r\n");
        RealSRInitFn real_fn = (RealSRInitFn)dlsym(RTLD_NEXT, "_ZN12ScreenRecordC1EP22IScreenRecordCallbacksiii");
        if (real_fn) real_fn(self, cb, w, h, fps);
        return;
    }

    int was_live = 0;
    int was_single_card = 0; /* L3 fix: snapshot once under g_mu */
    uint32_t ret_gen = 0;
    pthread_mutex_lock(&g_mu);
    g_prev_knob_select = 0;
    g_prev_knob_back = 0;
    g_prev_knob_home = 0;
    g_ts_down = 0;
    g_ts_target = RX_HIT_NONE;
    g_tp_touching = 0;
    g_tp_click_down = 0;
    g_oem_pressed = 0;
    was_single_card = g_cp_only_single_card;

    if (g_live_session_started || (g_state == ST_CONNECTING_DEV && g_commit_worker_count == 0)) {
        was_live = 1;
        g_live_session_started = 0;
        g_pairing_accepted_mac[0] = '\0';
        g_boot_autoconn_done = 1;
        g_autoconn_armed = 0;
        g_commit_gen++;
        ret_gen = g_commit_gen;
        g_selected = 0;
        g_pressed = 0;
        g_long_press_fired = 0;
        g_active_row = -1;
        g_delete_row = -1;
        g_delete_mac[0] = '\0';
        g_timeout_row = -1;
        g_target_mac[0] = '\0';
        g_block_cur_bt = 0;
        if (was_single_card) {
            g_state = ST_PAIRING;
            g_target_proto = PROTO_CP;
            g_bt_opened = 1;
            set_bt_idle_flag(0);
        } else {
            g_state = ST_IDLE;
            g_target_proto = PROTO_ANY;
            g_bt_opened = 0;
            set_bt_idle_flag(1);
        }
    }
    g_dirty = 1;
    pthread_mutex_unlock(&g_mu);

    if (was_live) {
        if (was_single_card) {
            mlog("ScreenRecord Jolion: CP_ONLY fallback post-session -> open CarPlay discovery (gen=%u)", ret_gen);
            trigger_cp_only_connect(1, "POST_LIVE");
        } else {
            mlog("ScreenRecord Jolion: reset to quiet idle on session start (gen=%u)", ret_gen);
            (void)spawn_detached_small(cancel_bt_worker, (void *)(uintptr_t)ret_gen);
        }
    }

    pthread_mutex_lock(&g_sr_mu);
    if (g_active_sr) {
        stop_custom_sr_locked(g_active_sr);
    }
    CustomScreenPriv *p = (CustomScreenPriv *)calloc(1, sizeof(CustomScreenPriv));
    if (!p) {
        pthread_mutex_unlock(&g_sr_mu);
        RealSRInitFn real_fn = (RealSRInitFn)dlsym(RTLD_NEXT, "_ZN12ScreenRecordC1EP22IScreenRecordCallbacksiii");
        if (real_fn) real_fn(self, cb, w, h, fps);
        return;
    }
    p->magic = CUSTOM_SR_MAGIC;
    p->cb = cb;
    p->width = w;
    p->height = h;
    p->fps = fps;
    p->stop = 0;
    p->is_custom = 1;
    if (pthread_create(&p->th, NULL, menu_render_thread, p) != 0) {
        free(p);
        pthread_mutex_unlock(&g_sr_mu);
        RealSRInitFn real_fn = (RealSRInitFn)dlsym(RTLD_NEXT, "_ZN12ScreenRecordC1EP22IScreenRecordCallbacksiii");
        if (real_fn) real_fn(self, cb, w, h, fps);
        return;
    }
    g_active_sr = p;
    register_custom_sr_locked(p);
    *(void **)self = p;
    pthread_mutex_unlock(&g_sr_mu);
}

static void custom_sr_dtor(void *self) {
    /* H3 fix: check explicit registry so stopped-but-unfreed CustomScreenPriv NEVER falls into stock dtor */
    pthread_mutex_lock(&g_sr_mu);
    CustomScreenPriv *p = self ? *(CustomScreenPriv **)self : NULL;
    if (p && unregister_custom_sr_locked(p)) {
        if (p->is_custom) {
            stop_custom_sr_locked(p);
        }
        p->magic = 0;
        free(p);
        *(void **)self = NULL;
        pthread_mutex_unlock(&g_sr_mu);
        return;
    }
    pthread_mutex_unlock(&g_sr_mu);
    RealSRDtorFn real_fn = (RealSRDtorFn)dlsym(RTLD_NEXT, "_ZN12ScreenRecordD1Ev");
    if (real_fn) real_fn(self);
}

void _ZN12ScreenRecordC1EP22IScreenRecordCallbacksiii(void *self, void *cb, int w, int h, int fps) {
    custom_sr_init(self, cb, w, h, fps);
}
void _ZN12ScreenRecordC2EP22IScreenRecordCallbacksiii(void *self, void *cb, int w, int h, int fps) {
    custom_sr_init(self, cb, w, h, fps);
}
void _ZN12ScreenRecordD1Ev(void *self) {
    custom_sr_dtor(self);
}
void _ZN12ScreenRecordD2Ev(void *self) {
    custom_sr_dtor(self);
}
void _ZN12ScreenRecord8resetFpsEi(void *self, int fps) {
    if (!g_active) {
        RealSRResetFpsFn real_fn = (RealSRResetFpsFn)dlsym(RTLD_NEXT, "_ZN12ScreenRecord8resetFpsEi");
        if (real_fn) real_fn(self, fps);
        return;
    }
    (void)self; (void)fps;
}

/*
 * Resolve every stock hook target for this protocol pack. Exported symbols come from dlsym();
 * non-exported libSdCarplay.so data is <load base> + file offset. Returns -1 (FAIL-OPEN) if any
 * mandatory piece cannot be proven to be the expected library, so a mismatched pack never gets hooked.
 */
static int sd_resolve_addresses(void) {
    memset(&g_sd, 0, sizeof(g_sd));
    g_sd.cmd_hid_proc_ext = (uintptr_t)dlsym(RTLD_DEFAULT, "cmdHidMsgProcExt");
    Dl_info di;
    memset(&di, 0, sizeof(di));
    if (!g_sd.cmd_hid_proc_ext || !dladdr((void *)g_sd.cmd_hid_proc_ext, &di) || !di.dli_fbase ||
        !di.dli_fname || !strstr(di.dli_fname, "libSdCarplay")) {
        mlog("sd_resolve: cmdHidMsgProcExt not found in libSdCarplay.so (fname=%s)", di.dli_fname ? di.dli_fname : "?");
        return -1;
    }
    uintptr_t base = (uintptr_t)di.dli_fbase;
    if (g_sd.cmd_hid_proc_ext - base != SDCP_OFF_CMD_HID_PROC_EXT) {
        mlog("sd_resolve: libSdCarplay anchor mismatch (cmdHidMsgProcExt at +0x%x, want +0x%x) -> wrong protocol pack",
             (unsigned)(g_sd.cmd_hid_proc_ext - base), (unsigned)SDCP_OFF_CMD_HID_PROC_EXT);
        return -1;
    }
    g_sd.cfstr_uuid       = base + SDCP_OFF_CFSTR_UUID;
    g_sd.cfstr_hid_report = base + SDCP_OFF_CFSTR_HID_REPORT;
    g_sd.is_scale_y       = base + SDCP_OFF_IS_SCALE_Y;
    g_sd.is_scale_x       = base + SDCP_OFF_IS_SCALE_X;
    g_sd.touch_h_arr      = base + SDCP_OFF_TOUCH_H_ARR;
    g_sd.touch_w_arr      = base + SDCP_OFF_TOUCH_W_ARR;
    g_sd.ts_uuid_arr      = base + SDCP_OFF_TS_UUID_ARR;
    g_sd.ts_type_arr      = base + SDCP_OFF_TS_TYPE_ARR;

    g_sd.cf_dict_get_val  = (uintptr_t)dlsym(RTLD_DEFAULT, "CFDictionaryGetValue");
    g_sd.cf_dict_get_data = (uintptr_t)dlsym(RTLD_DEFAULT, "CFDictionaryGetData");
    g_sd.cf_str_cmp       = (uintptr_t)dlsym(RTLD_DEFAULT, "CFStringCompare");
    g_sd.cf_str_get_cstr  = (uintptr_t)dlsym(RTLD_DEFAULT, "CFStringGetCString");
    g_sd.get_screen_mode  = (uintptr_t)dlsym(RTLD_DEFAULT, "_Z25getScreenModeFromInitModeP18AirPlayModeChanges");
    if (!g_sd.get_screen_mode) g_sd.get_screen_mode = SD_EXE_GET_SCREEN_MODE;
    g_sd.borrow_flag      = (uintptr_t)dlsym(RTLD_DEFAULT, "screen_borrow_front_flag");
    g_sd.borrow_ref       = (uintptr_t)dlsym(RTLD_DEFAULT, "screen_borrow_count_ref");
    g_sd.request_ui       = (uintptr_t)dlsym(RTLD_DEFAULT, "AirplayClientSendCmdRequestUI");
    g_sd.ap_session_start = (uintptr_t)dlsym(RTLD_DEFAULT, "AirPlayReceiverSessionStart"); /* optional */
    if (!g_sd.cf_dict_get_val || !g_sd.cf_dict_get_data || !g_sd.cf_str_cmp || !g_sd.cf_str_get_cstr ||
        !g_sd.borrow_flag || !g_sd.borrow_ref || !g_sd.request_ui) {
        mlog("sd_resolve: missing exported symbol (CF*=%p/%p/%p/%p borrow=%p/%p ui=%p)",
             (void *)g_sd.cf_dict_get_val, (void *)g_sd.cf_dict_get_data, (void *)g_sd.cf_str_cmp,
             (void *)g_sd.cf_str_get_cstr, (void *)g_sd.borrow_flag, (void *)g_sd.borrow_ref, (void *)g_sd.request_ui);
        return -1;
    }
    return 0;
}

__attribute__((constructor))
static void jolion_menu_init(void) {
    char exe[256] = {0};
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    unsetenv("LD_PRELOAD");
    if (n <= 0 || strstr(exe, "sdDongle") == NULL) {
        g_active = 0;
        g_aa_mode = 0;
        return;
    }

    ensure_cond_monotonic();
    load_dongle_config();

    int lt = read_link_type_file();
    if (lt != 0 || g_op_mode == MODE_AA_ONLY) {
        g_active = 0;
        g_aa_mode = 1;
        set_bt_idle_flag(0);
        unlink(AA_WD_LIVE);
        unlink(AA_WD_DISC);
        unlink(AA_WD_EVER_DISC);
        unlink(AA_WD_BT_RECONN);
        if (g_op_mode == MODE_AA_ONLY) {
            mlog("libjolion_menu V1.0: mode=aa_only (link_type=%d) -> AA Watchdog DISABLED", lt);
            return;
        }
        mlog("libjolion_menu V1.0: sdDongle link_type=%d (live AA mode) -> AA Watchdog ACTIVE", lt);
        pthread_t th;
        if (pthread_create(&th, NULL, aa_watchdog_thread, NULL) == 0) {
            pthread_detach(th);
        }
        return;
    }

    if (rx_load_resources(&g_res, ASSETS_PATH, FONT_PATH) != 0) {
        mlog("libjolion_menu V1.0: resource validation failed -> FAIL-OPEN to factory UI");
        set_bt_idle_flag(0);
        return;
    }
    g_res_loaded = 1;

    if (rx_preflight_libsdvenc_ex(0) != 0) {
        mlog("libjolion_menu V1.0: libsdvenc preflight check failed -> FAIL-OPEN to factory UI");
        rx_free_resources(&g_res);
        g_res_loaded = 0;
        set_bt_idle_flag(0);
        return;
    }

    if (sd_resolve_addresses() != 0) {
        mlog("libjolion_menu V1.0: stock hook targets not resolved -> FAIL-OPEN to factory UI");
        rx_free_resources(&g_res);
        g_res_loaded = 0;
        set_bt_idle_flag(0);
        return;
    }

    /* H1 fix + AirPlay live-name stub: build relocated prologue stubs in one RX page */
    uint32_t *stubs = (uint32_t *)mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stubs == MAP_FAILED) {
        mlog("libjolion_menu V1.0: mmap stubs failed -> FAIL-OPEN to factory UI");
        rx_free_resources(&g_res);
        g_res_loaded = 0;
        set_bt_idle_flag(0);
        return;
    }
    {
        /* Stub 0: cmdHidMsgProcExt prologue (4 insns) relocated with $t9 = original entry so the PIC
         * $gp setup stays valid, then resume at original + 0x10 */
        uint32_t hid_orig = (uint32_t)ADDR_SD_CMD_HID_PROC_EXT;
        uint32_t hid_resume = hid_orig + 0x10u;
        uint32_t *hid_stub = &stubs[0];
        hid_stub[0] = 0x3c190000u | (hid_orig >> 16);            /* lui   t9, hi(orig) */
        hid_stub[1] = 0x37390000u | (hid_orig & 0xffffu);        /* ori   t9, t9, lo(orig) */
        hid_stub[2] = EXPECTED_SD_HID0;                          /* lui   gp, 0x4 */
        hid_stub[3] = EXPECTED_SD_HID1;                          /* addiu gp, gp, -0xcc8 */
        hid_stub[4] = EXPECTED_SD_HID2;                          /* addu  gp, gp, t9 */
        hid_stub[5] = EXPECTED_SD_HID3;                          /* addiu sp, sp, -128 */
        hid_stub[6] = 0x3c190000u | (hid_resume >> 16);          /* lui   t9, hi(resume) */
        hid_stub[7] = 0x37390000u | (hid_resume & 0xffffu);      /* ori   t9, t9, lo(resume) */
        hid_stub[8] = 0x03200008u;                               /* jr    t9 */
        hid_stub[9] = 0x00000000u;                               /* nop */

        /* Stub 1: AirPlayReceiverSessionStart prologue (resume via dead $v0, preserving the $t9 loaded by the 4th insn) */
        if (ADDR_SD_AP_SESSION_START) {
            uint32_t ap_orig = (uint32_t)ADDR_SD_AP_SESSION_START;
            uint32_t ap_resume = ap_orig + 0x10u;
            uint32_t *ap_stub = &stubs[16];
            ap_stub[0] = 0x3c190000u | (ap_orig >> 16);          /* lui   t9, hi(orig) */
            ap_stub[1] = 0x37390000u | (ap_orig & 0xffffu);      /* ori   t9, t9, lo(orig) */
            ap_stub[2] = EXPECTED_SD_AP0;                        /* lui   gp, 0x3 */
            ap_stub[3] = EXPECTED_SD_AP1;                        /* addiu gp, gp, 0x5080 */
            ap_stub[4] = EXPECTED_SD_AP2;                        /* addu  gp, gp, t9 */
            ap_stub[5] = EXPECTED_SD_AP3;                        /* lw    t9, -0x7e8c(gp) */
            ap_stub[6] = 0x3c020000u | (ap_resume >> 16);        /* lui   v0, hi(resume) */
            ap_stub[7] = 0x34420000u | (ap_resume & 0xffffu);    /* ori   v0, v0, lo(resume) */
            ap_stub[8] = 0x00400008u;                            /* jr    v0 */
            ap_stub[9] = 0x00000000u;                            /* nop */
            g_orig_ap_start = (OrigApStartFn)ap_stub;
        }

        __builtin___clear_cache((char *)stubs, (char *)stubs + 128);
#ifdef SYS_cacheflush
        syscall(SYS_cacheflush, (void *)stubs, 128, 3);
#endif
        (void)mprotect(stubs, 4096, PROT_READ | PROT_EXEC);
        g_orig_cmd_hid  = (OrigCmdHidFn)hid_stub;
    }

    static const uint32_t exp_hid[4] = { EXPECTED_SD_HID0, EXPECTED_SD_HID1, EXPECTED_SD_HID2, EXPECTED_SD_HID3 };
    static const uint32_t exp_gsm[4] = { EXPECTED_SD_GSM0, EXPECTED_SD_GSM1, EXPECTED_SD_GSM2, EXPECTED_SD_GSM3 };
    static const uint32_t exp_ap[4]  = { EXPECTED_SD_AP0,  EXPECTED_SD_AP1,  EXPECTED_SD_AP2,  EXPECTED_SD_AP3  };
    /* Pre-check that EVERY target page can be made writable before patching any of them, so a partial
     * install (HID patched, ForceDisplay not) can never leave the HID hook active while failing open. */
    int sites_ok = (verify_trampoline_words(ADDR_SD_CMD_HID_PROC_EXT, exp_hid, "sdDongle HID") == 0 &&
                    verify_trampoline_words(ADDR_SD_GET_SCREEN_MODE, exp_gsm, "sdDongle ForceDisplay") == 0 &&
                    probe_writable(ADDR_SD_CMD_HID_PROC_EXT, "sdDongle HID") == 0 &&
                    probe_writable(ADDR_SD_GET_SCREEN_MODE, "sdDongle ForceDisplay") == 0);
    uint32_t saved_hid[4], saved_gsm[4];
    if (sites_ok) {
        memcpy(saved_hid, (const void *)ADDR_SD_CMD_HID_PROC_EXT, sizeof(saved_hid));
        memcpy(saved_gsm, (const void *)ADDR_SD_GET_SCREEN_MODE, sizeof(saved_gsm));
    }
    if (!sites_ok ||
        install_trampoline(ADDR_SD_CMD_HID_PROC_EXT, (void *)my_sd_cmdHidMsgProcExt, "sdDongle HID") != 0 ||
        install_trampoline(ADDR_SD_GET_SCREEN_MODE, (void *)my_sd_getScreenModeFromInitMode, "sdDongle ForceDisplay") != 0 ||
        rx_preflight_libsdvenc_ex(1) != 0) {
        int hid_restored = 1;
        if (sites_ok) {
            /* Belt and braces: restore any site already patched. */
            hid_restored = (restore_site(ADDR_SD_CMD_HID_PROC_EXT, saved_hid) == 0);
            (void)restore_site(ADDR_SD_GET_SCREEN_MODE, saved_gsm);
        }
        g_menu_failed = 1;
        mlog("libjolion_menu V1.0: trampoline/encoder install failed -> FAIL-OPEN to factory UI");
        /* If the HID hook could not be removed it forwards through the stub, so the stub must stay mapped */
        if (hid_restored) {
            g_orig_cmd_hid = NULL;
            g_orig_ap_start = NULL;
            munmap(stubs, 4096);
        }
        rx_free_resources(&g_res);
        g_res_loaded = 0;
        set_bt_idle_flag(0);
        return;
    }

    /* Optional, default OFF (config ap_name_sync=1): hook AirPlayReceiverSessionStart for live iOS device name sync */
    if (g_ap_name_sync && g_orig_ap_start &&
        verify_trampoline_words(ADDR_SD_AP_SESSION_START, exp_ap, "sdDongle AirPlayStart") == 0) {
        (void)install_trampoline(ADDR_SD_AP_SESSION_START, (void *)my_sd_AirPlayReceiverSessionStart, "sdDongle AirPlayStart");
    }

    g_boot_init_ms = now_mono_ms();
    g_active = 1;
    g_aa_mode = 0;
    g_state = ST_IDLE;
    g_selected = 0;
    g_active_row = -1;
    g_delete_row = -1;
    g_timeout_row = -1;
    unlink(TARGET_MAC_PATH);
    set_bt_idle_flag(1);
    if (unlink(NO_AUTOCONN_FLAG) == 0) {
        g_boot_autoconn_done = 1;
        mlog("AUTO_CONNECT: skipped once, Android Auto has just ended");
    }

    reload_menu_rows_safe();
    mlog("libjolion_menu V1.0: ACTIVE in %s (Jolion 1920x720 20250327JL1 mode=%s autoconn=%ds rows=%d)",
         exe, op_mode_name(g_op_mode), g_autoconn_delay_s, g_row_count);
}
