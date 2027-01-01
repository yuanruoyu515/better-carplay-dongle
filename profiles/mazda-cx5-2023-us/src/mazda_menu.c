#define _GNU_SOURCE
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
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

#include "mazda_render_v4.h"

/*
 * libmazda_menu V4.5 (202603131337MZ19)
 *   - Dynamic Multi-Device Minimalist Mazda Selection Menu (1280x480)
 *   - Configurable Operating Modes (/usr/data/dongle_config.txt):
 *       * menu    : Dual-protocol multi-device menu with optional 5–30s boot auto-connect
 *       * cp_only : Dedicated CarPlay Launch Screen + strict CarPlay-only protocol isolation
 *       * aa_only : Direct native Android Auto (no menu UI, watchdog disabled)
 *   - On-device renderer + libsdvenc (x264 Baseline) lazy-cached IDR encoder
 *   - Active Targeted Bluetooth MAC Reconnect (via libmazda_name.so -> sdsdk 0x00412fd0)
 *   - Dual-Layer Live Device Name Sync: AirPlayReceiverSessionStart clientName hook + BT name refresh
 *   - Automatic Device Discovery & Unified MRU Persistence (/usr/data/mazda_devices.txt)
 *   - Circular rotary wrap-around, 4-layer press-again cancel, 1.2s long-press delete
 *   - Smart AA Disconnect Auto-Return Watchdog (2s car-USB off / 8s passive Wi-Fi grace / 12s-25s AOA stall recovery)
 */

#define ASSETS_V4_PATH  "/etc/mazda_assets_v4.bin"
#define FONT_V4_PATH    "/etc/mazda_font_v4.bin"
#define DEVICES_DB_PATH "/usr/data/mazda_devices.txt"
#define CONFIG_PATH     "/usr/data/dongle_config.txt"
#define LOG_PATH        "/tmp/mazda_menu.log"
#define LOG_ROTATE_PATH "/tmp/mazda_menu.log.1"
#define LOG_MAX_BYTES   65536
#define NEXT_AA_FLAG    "/usr/data/.next_boot_aa"
#define LINK_TYPE_PROP  "/usr/data/property/persist.sys.link.type"
#define TARGET_MAC_PATH "/tmp/.mazda_target_mac"
#define BT_IDLE_FLAG    "/tmp/.mazda_bt_idle"

/* Tmpfs IPC files for AA Watchdog across sdDongle parent/child fork() restarts */
#define AA_WD_LIVE          "/tmp/.aa_wd_live"          /* True live AA: Wi-Fi TCP + car USB AOA */
#define AA_WD_LIVE_PID      "/tmp/.aa_wd_live_pid"      /* Child PID owning the current LIVE AA session */
#define AA_WD_DISC          "/tmp/.aa_wd_disc"          /* AA disconnect timestamp (ms) */
#define AA_WD_EVER_DISC     "/tmp/.aa_wd_ever_disc"     /* Seen at least one AA disconnect */
#define AA_WD_WIFI_UP       "/tmp/.aa_wd_wifi_up"       /* Phone Wi-Fi TCP connected (switch_board_mode(1,2) / stopAutoExtProcesss) */
#define AA_WD_AOA_OK        "/tmp/.aa_wd_aoa_ok"        /* Latest AoaServicePrivate::aoaNotify(true) */
#define AA_WD_USB_READY     "/tmp/.aa_wd_usb_ready"     /* Car USB AOA confirmed for live AA */
#define AA_WD_CAR_USB_DISC  "/tmp/.aa_wd_car_usb_disc"  /* Car USB dropped while AOA active (ignition off) */
#define AA_WD_REPLUGGING    "/tmp/.aa_wd_replugging"    /* Guard flag during watchdog soft USB re-plug */
#define AA_WD_FLAP          "/tmp/.aa_wd_flap"          /* Disconnect flap counter: "<win_start_ms> <count>" */
#define AA_WD_HISTORY_LOG   "/usr/data/log/aa_wd_history.log"
#define AA_WD_HISTORY_OLD   "/usr/data/log/aa_wd_history.log.1"
#define AA_WD_HISTORY_MAX   16384
#define OTG_SWITCH_PATH     "/sys/devices/platform/apb/10000000.otg_new_phy/sw_switch_hsotg"
#define GADGET_BASE_PATH    "/sys/kernel/config/usb_gadget/ingenic"
#define LOG_SYMLINK_PATH    "/usr/data/log/mazda_menu.log"
#define LOG_ROTATE_SYMLINK  "/usr/data/log/mazda_menu.log.1"

/* Exact addresses verified from BY_202603131337 /usr/bin/sdDongle (non-PIE MIPS32el) */
#define ADDR_SD_FAKE_AUTO_EXIT_LO   0x00416cc0u /* FakeAuto exit/disconnect func */
#define ADDR_SD_FAKE_AUTO_EXIT_HI   0x00416d34u
#define ADDR_SD_STOP_AUTO_EXT_LO    0x004187acu /* FakeAutoImpl::stopAutoExtProcesss() */
#define ADDR_SD_STOP_AUTO_EXT_HI    0x004188b8u
#define ADDR_SD_CMD_HID_PROC_EXT    0x0042f678u
#define ADDR_SD_CF_DICT_GET_DATA    0x004a7130u
#define ADDR_SD_CFSTR_HID_REPORT    0x0051e5d0u
#define ADDR_SD_GET_SCREEN_MODE     0x00419230u /* getScreenModeFromInitMode(AirPlayModeChanges *) */
#define ADDR_SD_BORROW_FLAG         0x005680e8u /* screen_borrow_front_flag */
#define ADDR_SD_BORROW_REF          0x005680ecu /* screen_borrow_count_ref */
#define ADDR_SD_AP_SESSION_START    0x00473930u /* OSStatus AirPlayReceiverSessionStart(session, startInfo) */
#define EXPECTED_SD_HID0            0x3c1c0014u /* lui gp, 0x14 */
#define EXPECTED_SD_HID1            0x279ceab8u /* addiu gp, gp, -5448 */
#define EXPECTED_SD_HID2            0x0399e021u /* addu gp, gp, t9 */
#define EXPECTED_SD_HID3            0x27bdff80u /* addiu sp, sp, -128 */
#define EXPECTED_SD_GSM0            0x8c830000u /* lw v1, 0(a0) */
#define EXPECTED_SD_GSM1            0x24020001u /* li v0, 1 */
#define EXPECTED_SD_GSM2            0x14620007u /* bne v1, v0, +0x28 */
#define EXPECTED_SD_GSM3            0x24050003u /* li a1, 3 */
#define EXPECTED_SD_AP0             0x3c1c0010u /* lui gp, 0x10 */
#define EXPECTED_SD_AP1             0x279ca800u /* addiu gp, gp, -0x5800 */
#define EXPECTED_SD_AP2             0x0399e021u /* addu gp, gp, t9 */
#define EXPECTED_SD_AP3             0x8f9981b0u /* lw t9, -0x7e50(gp) */

/* Verified return offsets in libSdCommon.so BtServicePrivate::msgProc */
#define LIBSD_OFF_REJECT_LINK_SET   0x0000dcd4u /* jalr at 0xdccc: rejected phone path */
#define LIBSD_OFF_SWITCH_AA_SET     0x0000ddacu /* jalr at 0xdda4: Android connected -> switch AA */

/* libsdvenc.so: h264_soft_new_video_encoder_handle + 0x1b8 loads &"high" for x264_param_apply_profile */
#define VENC_PROFILE_INSN_OFF       0x1b8u      /* 0x76f98 - 0x76de0 */
#define VENC_PROFILE_HIGH_INSN      0x24a5c7a8u /* addiu a1, a1, -0x3858 ("high") */
#define VENC_PROFILE_BASELINE_INSN  0x24a5c794u /* addiu a1, a1, -0x386c ("baseline") */

/* Function pointer typedefs */
typedef void (*ScreenCallbackFn)(void *cb, const uint8_t *data, int len, int is_sps_pps);
typedef const uint8_t *(*CFDictGetDataFn)(const void *dict, const void *key, void *buf, size_t max_len, size_t *out_len, int *out_err);
typedef int  (*OrigCmdHidFn)(void *dict, char *out_flag);
typedef int  (*OrigApStartFn)(void *inSession, const void *inStartInfo);
typedef int  (*SendCmdFn)(const char *cmd);
typedef int  (*PropGetStrFn)(const char *key, char *val);
typedef int  (*PropSetIntFn)(const char *key, int val);
typedef int  (*SwitchBoardFn)(int board, int mode);
typedef void (*BtMsgProcFn)(void *self, const char *msg);
typedef void (*AoaUeventFn)(void *self, const char *msg);
typedef void (*AoaNotifyFn)(void *self, bool ok);
typedef pid_t (*ForkFn)(void);

/* libsdvenc.so (x264) dynamic symbols */
typedef void *(*VencNewFn)(int in_w, int in_h, int out_w, int out_h);
typedef void  (*VencDestroyFn)(void *ctx);
typedef int   (*X264EncodeFn)(void *h, void **pp_nal, int *pi_nal, void *pic_in, void *pic_out);

enum MenuState {
    ST_IDLE           = 0, /* Manual wait: BT gated (AT#P0), no spinner */
    ST_CONNECTING_DEV = 1, /* Actively connecting a chosen device (or fallback CP/AA) */
    ST_PAIRING        = 2, /* "+ 连接其他设备": BT open, accepts any new iPhone or Android */
    ST_DELETE_CONFIRM = 3  /* Inline 5s destructive confirm ("再按移除") after 1.2s hold */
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
static int g_autoconn_delay_s = 0; /* 0 (off), 5, 10, 15, 20, 30 */
static volatile int g_menu_failed = 0; /* H1 fix: runtime encoder fail-open without mutating g_active */
#define MENU_LIVE() (g_active && !g_menu_failed)
static OrigCmdHidFn  g_orig_cmd_hid = NULL;
static OrigApStartFn g_orig_ap_start = NULL;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_db_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_sr_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cv;
static int g_cv_inited = 0;

static MenuRow g_rows[MAX_MENU_ROWS];
static int     g_row_count = 0;

static volatile int      g_state = ST_IDLE;
static volatile int      g_selected = 0;
static volatile int      g_pressed = 0;
static int64_t           g_press_down_ms = 0;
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
static volatile int      g_prev_select = 0;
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
static AoaUeventFn   g_real_aoa_uevent   = NULL;
static AoaNotifyFn   g_real_aoa_notify   = NULL;
static ForkFn        g_real_fork         = NULL;
static pid_t         g_aa_parent_pid     = 0;
static volatile int  g_aa_kick_wifi_busy = 0;

static void disassoc_wifi_stas(void);

/* On-device V4 renderer + libsdvenc encoder + lazy H.264 IDR cache */
static V4Resources   g_res;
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

#define FRAME_CACHE_CAP 64
static CachedFrame g_cache[FRAME_CACHE_CAP];
static int         g_cache_count = 0;
static int         g_cache_next_evict = 0;
static CachedFrame g_countdown_frame = {0, NULL, 0};

static uint8_t *g_tx_buf = NULL;
static size_t   g_tx_cap = 0;

/* ==================== Utilities & Logging ==================== */

static int64_t now_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static void log_atfork_prepare(void) {
    pthread_mutex_lock(&g_log_mu);
}

static void log_atfork_parent(void) {
    pthread_mutex_unlock(&g_log_mu);
}

static void log_atfork_child(void) {
    pthread_mutex_init(&g_log_mu, NULL);
}

static void ensure_log_atfork(void) {
    static int s_registered = 0;
    if (!s_registered) {
        s_registered = 1;
        (void)pthread_atfork(log_atfork_prepare, log_atfork_parent, log_atfork_child);
    }
}

static void mlog(const char *fmt, ...) {
    pthread_mutex_lock(&g_log_mu);
    struct stat st;
    if (stat(LOG_PATH, &st) == 0 && st.st_size >= LOG_MAX_BYTES) {
        rename(LOG_PATH, LOG_ROTATE_PATH);
    }
    FILE *f = fopen(LOG_PATH, "a");
    if (f) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        fprintf(f, "[%ld.%03ld] ", (long)ts.tv_sec, ts.tv_nsec / 1000000L);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fputc('\n', f);
        fclose(f);
    }
    pthread_mutex_unlock(&g_log_mu);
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
        v4_clean_device_name(p3, d->name, sizeof(d->name));
        if (d->name[0] == '\0') {
            strcpy(d->name, proto == PROTO_CP ? "iPhone" : "Android");
        }
    }
    fclose(f);
    return count;
}

static int compare_devices_cp_first(const void *a, const void *b) {
    const SavedDevice *da = (const SavedDevice *)a;
    const SavedDevice *db = (const SavedDevice *)b;
    /* Pure most-recently-used first (CarPlay and Android Auto unified) */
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
        v4_clean_device_name(raw_name, clean_name, sizeof(clean_name));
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
            /* Evict oldest */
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

    qsort(devs, (size_t)count, sizeof(SavedDevice), compare_devices_cp_first);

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
    qsort(devs, (size_t)count, sizeof(SavedDevice), compare_devices_cp_first);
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

/* Load rows from disk OUTSIDE g_mu, then atomically swap & re-locate active/delete indices under g_mu */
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
            qsort(cp_devs, (size_t)cp_count, sizeof(SavedDevice), compare_devices_cp_first);
            int show = cp_count > 3 ? 3 : cp_count;
            for (int i = 0; i < show; i++) {
                tmp[i].kind = ROW_DEVICE_CP;
                strcpy(tmp[i].mac, cp_devs[i].mac);
                snprintf(tmp[i].name, sizeof(tmp[i].name), "%s", cp_devs[i].name);
            }
            tmp[show].kind = ROW_ADD_NEW;
            strcpy(tmp[show].name, "连接其他设备");
            tmp_count = show + 1;
        }
    } else if (count == 0) {
        tmp[0].kind = ROW_FALLBACK_CP;
        strcpy(tmp[0].name, "CarPlay");
        tmp[1].kind = ROW_FALLBACK_AA;
        strcpy(tmp[1].name, "Android Auto");
        tmp_count = 2;
    } else {
        qsort(devs, (size_t)count, sizeof(SavedDevice), compare_devices_cp_first);
        int show = count > 3 ? 3 : count;
        for (int i = 0; i < show; i++) {
            tmp[i].kind = (devs[i].proto == PROTO_CP) ? ROW_DEVICE_CP : ROW_DEVICE_AA;
            strcpy(tmp[i].mac, devs[i].mac);
            snprintf(tmp[i].name, sizeof(tmp[i].name), "%s", devs[i].name);
        }
        tmp[show].kind = ROW_ADD_NEW;
        strcpy(tmp[show].name, "连接其他设备");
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

        /* Re-locate active_row and delete_row by MAC/kind so row re-sorting never misaligns UI */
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

static void ensure_one_symlink(const char *link_path, const char *target_path) {
    char cur[128] = {0};
    ssize_t n = readlink(link_path, cur, sizeof(cur) - 1);
    if (n > 0 && strcmp(cur, target_path) == 0) return;
    unlink(link_path);
    (void)symlink(target_path, link_path);
}

static void ensure_log_symlink(void) {
    ensure_one_symlink(LOG_SYMLINK_PATH, LOG_PATH);
    ensure_one_symlink(LOG_ROTATE_SYMLINK, LOG_ROTATE_PATH);
}

/* M1 fix: persist key AA Watchdog milestones to /usr/data/log/aa_wd_history.log so reboot reasons survive */
static void aa_wd_persist_note(int do_fsync, const char *fmt, ...) {
    struct stat st;
    if (stat(AA_WD_HISTORY_LOG, &st) == 0 && st.st_size >= AA_WD_HISTORY_MAX) {
        rename(AA_WD_HISTORY_LOG, AA_WD_HISTORY_OLD);
    }
    char line[320];
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int n = snprintf(line, sizeof(line), "[%ld.%03ld pid=%d] ",
                     (long)ts.tv_sec, ts.tv_nsec / 1000000L, (int)getpid());
    if (n < 0 || (size_t)n >= sizeof(line) - 2) return;
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof(line) - (size_t)n - 1, fmt, ap);
    va_end(ap);
    if (m < 0) return;
    size_t total = (size_t)n + (size_t)m;
    if (total >= sizeof(line) - 1) total = sizeof(line) - 2;
    line[total++] = '\n';

    int fd = open(AA_WD_HISTORY_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        if (write(fd, line, total) < 0) {
            /* best effort */
        }
        if (do_fsync) (void)fsync(fd);
        close(fd);
    }
}

static void write_ms_file(const char *path, int64_t val) {
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d.%lx", path, (int)getpid(), (unsigned long)pthread_self());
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

static void write_sysfs_str(const char *path, const char *val) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return;
    size_t len = strlen(val);
    if (write(fd, val, len) < 0) {
        /* best effort */
    }
    close(fd);
}

static void aa_wd_clear_all_files(void) {
    unlink(AA_WD_LIVE);
    unlink(AA_WD_LIVE_PID);
    unlink(AA_WD_DISC);
    unlink(AA_WD_EVER_DISC);
    unlink(AA_WD_WIFI_UP);
    unlink(AA_WD_AOA_OK);
    unlink(AA_WD_USB_READY);
    unlink(AA_WD_CAR_USB_DISC);
    unlink(AA_WD_REPLUGGING);
    unlink(AA_WD_FLAP);
}

/* M4 fix: cap repeated disconnect/reconnect loops (3 disconnects within 60s -> force return to menu) */
static int aa_wd_record_disconnect_flap(int64_t now) {
    int64_t win_start = now;
    int count = 0;
    FILE *f = fopen(AA_WD_FLAP, "r");
    if (f) {
        long long ws = 0;
        int c = 0;
        if (fscanf(f, "%lld %d", &ws, &c) == 2 && ws > 0 && (now - (int64_t)ws) <= 60000) {
            win_start = (int64_t)ws;
            count = c;
        }
        fclose(f);
    }
    count++;
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d.%lx", AA_WD_FLAP, (int)getpid(), (unsigned long)pthread_self());
    f = fopen(tmp, "w");
    if (f) {
        fprintf(f, "%lld %d\n", (long long)win_start, count);
        fclose(f);
        rename(tmp, AA_WD_FLAP);
    }
    return count;
}

/* M3 fix: never block watchdog/reboot on wpa_cli; kick Wi-Fi STA asynchronously in detached worker */
static void *aa_wd_kick_wifi_worker(void *arg) {
    (void)arg;
    disassoc_wifi_stas();
    __sync_lock_release(&g_aa_kick_wifi_busy);
    return NULL;
}

static void aa_wd_kick_wifi_async(void) {
    if (__sync_lock_test_and_set(&g_aa_kick_wifi_busy, 1) != 0) return;
    if (spawn_detached_small(aa_wd_kick_wifi_worker, NULL) != 0) {
        __sync_lock_release(&g_aa_kick_wifi_busy);
    }
}

static void aa_wd_try_promote_live(int64_t now, const char *source) {
    int64_t wifi_ms = 0;
    int64_t aoa_ms = 0;
    if (read_ms_file(AA_WD_WIFI_UP, &wifi_ms) != 0 || wifi_ms <= 0 ||
        read_ms_file(AA_WD_AOA_OK, &aoa_ms) != 0 || aoa_ms <= 0 ||
        aoa_ms < wifi_ms - 2000) {
        return;
    }
    /* M2 fix: allow a fresh aoaNotify(true) within the 2s car-USB debounce window to cancel false reboot */
    int64_t car_disc_ms = 0;
    if (read_ms_file(AA_WD_CAR_USB_DISC, &car_disc_ms) == 0 && car_disc_ms > 0) {
        if (aoa_ms <= car_disc_ms) return;
        mlog("AA_WD: car USB AOA recovered within debounce (aoa=%lld > car_disc=%lld) -> cancelling reboot",
             (long long)aoa_ms, (long long)car_disc_ms);
    }
    write_ms_file(AA_WD_USB_READY, now);
    write_ms_file(AA_WD_LIVE_PID, (int64_t)getpid());
    write_ms_file(AA_WD_LIVE, now);
    unlink(AA_WD_DISC);
    unlink(AA_WD_CAR_USB_DISC);
    mlog("AA_WD: LIVE confirmed via %s (wifi=%lldms aoa=%lldms pid=%d) -> grace cancelled",
         source, (long long)wifi_ms, (long long)aoa_ms, (int)getpid());
    aa_wd_persist_note(0, "LIVE via %s (wifi=%lld aoa=%lld)", source, (long long)wifi_ms, (long long)aoa_ms);
}

/* H1 fix: guard self-induced USB_STATE=DISCONNECTED, reset wedged accessory.usb0 -> mtp.gs0, never strand in host */
static void aa_wd_soft_replug_usb(void) {
    write_ms_file(AA_WD_REPLUGGING, now_mono_ms());

    /* Re-check LIVE & CAR_USB_DISC AFTER setting guard flag to prevent racing a just-established AOA session */
    if (access(AA_WD_LIVE, F_OK) == 0 || access(AA_WD_CAR_USB_DISC, F_OK) == 0) {
        unlink(AA_WD_REPLUGGING);
        return;
    }

    write_sysfs_str(OTG_SWITCH_PATH, "host\n");
    usleep(300000);

    /* If gadget got wedged in accessory mode (18d1:2d00), cleanly reset configfs back to MTP (18d1:4ee1) */
    if (access(GADGET_BASE_PATH "/configs/b.1/accessory.usb0", F_OK) == 0) {
        mlog("AA_WD: soft re-plug resetting wedged accessory.usb0 -> mtp.gs0");
        write_sysfs_str(GADGET_BASE_PATH "/UDC", "\n");
        usleep(100000);
        unlink(GADGET_BASE_PATH "/configs/b.1/accessory.usb0");
        (void)symlink(GADGET_BASE_PATH "/functions/mtp.gs0",
                      GADGET_BASE_PATH "/configs/b.1/mtp.gs0");
        write_sysfs_str(GADGET_BASE_PATH "/idProduct", "0x4ee1\n");
        write_sysfs_str(GADGET_BASE_PATH "/UDC", "13500000.otg_new\n");
    }

    usleep(600000);

    /* Always restore device mode unless we are immediately rebooting on car USB disconnect */
    if (access(AA_WD_CAR_USB_DISC, F_OK) != 0) {
        write_sysfs_str(OTG_SWITCH_PATH, "device\n");
    }

    /* Let any self-induced USB_STATE=DISCONNECTED uevent drain before clearing guard */
    usleep(300000);
    unlink(AA_WD_REPLUGGING);
}

static void aa_wd_reboot_to_menu(const char *reason) {
    mlog("AA_WD: %s -> rebooting to Mazda device menu", reason);
    aa_wd_persist_note(1, "REBOOT_MENU: %s", reason);
    set_bt_idle_flag(1);
    unlink(NEXT_AA_FLAG);
    unlink(TARGET_MAC_PATH);
    unlink("/usr/data/property/persist.suding.connect.type");
    if (!g_real_prop_set_int) {
        g_real_prop_set_int = (PropSetIntFn)dlsym(RTLD_NEXT, "prop_set_int");
    }
    if (g_real_prop_set_int) {
        g_real_prop_set_int("persist.sys.link.type", 0);
    }
    /* Direct file fallback in case property_service IPC is slow */
    FILE *pf = fopen(LINK_TYPE_PROP, "w");
    if (pf) {
        fputs("0", pf);
        fflush(pf);
        fsync(fileno(pf));
        fclose(pf);
    }
    sync();
    reboot(RB_AUTOBOOT);
    /* Fallback if direct syscall lacks cap: try system reboot, never exit loop */
    (void)system("setprop persist.sys.link.type 0; sync; reboot");
}

/* H2 fix: handle child direct exit(0) (watchUsbAutoTimerProc / watchWlAutoTimerProc / crash) */
static void aa_wd_handle_direct_child_exit(const char *where) {
    int64_t now = now_mono_ms();
    set_bt_idle_flag(1);
    unlink(AA_WD_LIVE);
    unlink(AA_WD_LIVE_PID);
    unlink(AA_WD_WIFI_UP);
    unlink(AA_WD_USB_READY);
    unlink(AA_WD_AOA_OK);
    unlink(TARGET_MAC_PATH);
    if (access(AA_WD_DISC, F_OK) != 0) {
        write_ms_file(AA_WD_DISC, now);
    }
    write_ms_file(AA_WD_EVER_DISC, now);
    int flaps = aa_wd_record_disconnect_flap(now);
    if (flaps >= 3) {
        write_ms_file(AA_WD_CAR_USB_DISC, now);
        mlog("AA_WD: live child exited directly (%s), flap=%d/60s -> forcing immediate menu return",
             where, flaps);
        aa_wd_persist_note(1, "DIRECT_EXIT (%s) flap=%d -> force menu", where, flaps);
    } else {
        mlog("AA_WD: live child exited directly (%s), flap=%d/60s -> BT_IDLE set, 8s passive grace",
             where, flaps);
        aa_wd_persist_note(0, "DIRECT_EXIT (%s) flap=%d -> 8s grace", where, flaps);
    }
}

pid_t fork(void) {
    if (!g_real_fork) {
        g_real_fork = (ForkFn)dlsym(RTLD_NEXT, "fork");
    }
    if (!g_real_fork) return -1;

    if (g_aa_mode && g_op_mode != MODE_AA_ONLY &&
        g_aa_parent_pid > 0 && getpid() == g_aa_parent_pid) {
        /* If previous live AA child died via exit(0)/crash without calling switch_board_mode(1,3),
         * set BT_IDLE + AA_WD_DISC BEFORE spawning replacement child so it cannot auto-dial BT! */
        if (access(AA_WD_LIVE, F_OK) == 0 || access(AA_WD_USB_READY, F_OK) == 0) {
            aa_wd_handle_direct_child_exit("parent_respawn_fork");
        } else if (access(AA_WD_CAR_USB_DISC, F_OK) != 0 && access(AA_WD_WIFI_UP, F_OK) == 0) {
            unlink(AA_WD_WIFI_UP);
            unlink(AA_WD_AOA_OK);
            mlog("AA_WD: cleared stale WIFI_UP before child respawn fork()");
        }
    }
    return g_real_fork();
}

static void *aa_watchdog_thread(void *arg) {
    (void)arg;
    int64_t boot_ms = now_mono_ms();
    int ever_live = 0;
    int64_t last_disc_logged = 0;
    int64_t last_car_disc_kicked = 0;
    int64_t last_replug_wifi_ms = 0;

    mlog("AA_WD: parent watchdog started (pid=%d, car_usb=2s, wifi_grace=8s, usb_stall=12s/25s, init=60s)",
         (int)getpid());
    aa_wd_persist_note(0, "WATCHDOG_START (car=2s wifi=8s stall=12s/25s init=60s)");

    while (1) {
        usleep(500000);
        int64_t now = now_mono_ms();

        /* 1. True live AA: verify owning child PID is still alive (H2 belt-and-suspenders) */
        if (access(AA_WD_LIVE, F_OK) == 0) {
            int64_t live_pid = 0;
            if (read_ms_file(AA_WD_LIVE_PID, &live_pid) == 0 && live_pid > 1 &&
                kill((pid_t)live_pid, 0) != 0 && errno == ESRCH) {
                aa_wd_handle_direct_child_exit("watchdog_pid_esrch");
            } else {
                ever_live = 1;
                continue;
            }
        }

        /* 2. Strategy B (Branch 1): Car USB dropped while AOA was active (ignition OFF / unplug / flap cap) */
        int64_t car_disc_ms = 0;
        if (read_ms_file(AA_WD_CAR_USB_DISC, &car_disc_ms) == 0 && car_disc_ms > 0) {
            if (car_disc_ms != last_car_disc_kicked) {
                last_car_disc_kicked = car_disc_ms;
                set_bt_idle_flag(1);
                unlink(TARGET_MAC_PATH);
                aa_wd_kick_wifi_async();
                mlog("AA_WD: car USB off / force-menu at %lldms -> BT silenced + async Wi-Fi kick, reboot in 2s",
                     (long long)car_disc_ms);
            }
            if (now - car_disc_ms >= 2000) {
                if (access(AA_WD_LIVE, F_OK) == 0) {
                    ever_live = 1;
                    continue;
                }
                aa_wd_reboot_to_menu("Car USB disconnected (ignition off)");
                sleep(5);
                continue;
            }
            continue;
        }

        /* 3. Problem 1 Fix (C1 + H1): Phone Wi-Fi connected, awaiting car USB AOA enumeration */
        int64_t wifi_ms = 0;
        if (read_ms_file(AA_WD_WIFI_UP, &wifi_ms) == 0 && wifi_ms > 0 &&
            access(AA_WD_USB_READY, F_OK) != 0) {
            int64_t disc_ms = 0;
            if (read_ms_file(AA_WD_DISC, &disc_ms) == 0 && disc_ms > 0 && wifi_ms >= disc_ms) {
                /* Phone reconnected Wi-Fi during 8s grace window: allow 6s for car MTP->AOA switch */
                int64_t deadline = disc_ms + 8000;
                if (wifi_ms + 6000 > deadline) deadline = wifi_ms + 6000;
                if (now >= deadline) {
                    if (access(AA_WD_LIVE, F_OK) == 0) {
                        ever_live = 1;
                        continue;
                    }
                    aa_wd_reboot_to_menu("Wi-Fi reconnected in grace but car USB AOA did not come up");
                    sleep(5);
                    continue;
                }
                continue;
            }

            if (now - wifi_ms >= 12000 && last_replug_wifi_ms != wifi_ms) {
                last_replug_wifi_ms = wifi_ms;
                mlog("AA_WD: Wi-Fi up 12s without car USB AOA -> soft USB re-plug (host -> reset MTP -> device)");
                aa_wd_persist_note(0, "SOFT_REPLUG (wifi_ms=%lld)", (long long)wifi_ms);
                aa_wd_soft_replug_usb();
                continue;
            }
            if (now - wifi_ms >= 25000) {
                if (access(AA_WD_LIVE, F_OK) == 0) {
                    ever_live = 1;
                    continue;
                }
                aa_wd_reboot_to_menu("AA Wi-Fi up 25s but car USB AOA never enumerated");
                sleep(5);
                continue;
            }
            continue;
        }

        /* 4. Strategy B (Branch 2): Pure Wi-Fi disconnect -> 8s passive reconnect grace (no BT auto-dial) */
        int64_t disc_ms = 0;
        if (read_ms_file(AA_WD_DISC, &disc_ms) == 0 && disc_ms > 0) {
            const int64_t grace_ms = 8000;
            if (disc_ms != last_disc_logged) {
                last_disc_logged = disc_ms;
                mlog("AA_WD: pure Wi-Fi disconnect at %lldms -> 8s passive grace (BT auto-dial blocked)",
                     (long long)disc_ms);
            }
            if (now - disc_ms >= grace_ms) {
                if (access(AA_WD_LIVE, F_OK) == 0) {
                    ever_live = 1;
                    continue;
                }
                aa_wd_reboot_to_menu("AA Wi-Fi stayed disconnected past 8s grace");
                sleep(5);
                continue;
            }
            continue;
        }

        /* 5. Cold-boot safety net: if AA never reached true live within 60s, return to menu */
        if (!ever_live && (now - boot_ms >= 60000)) {
            if (access(AA_WD_LIVE, F_OK) == 0) {
                ever_live = 1;
                continue;
            }
            aa_wd_reboot_to_menu("AA never connected within 60s");
            sleep(5);
            continue;
        }
    }
    return NULL;
}

void _ZN17AoaServicePrivate9aoaNotifyEb(void *self, bool ok) {
    if (!g_real_aoa_notify) {
        g_real_aoa_notify = (AoaNotifyFn)dlsym(RTLD_NEXT, "_ZN17AoaServicePrivate9aoaNotifyEb");
    }
    if (g_aa_mode && g_op_mode != MODE_AA_ONLY) {
        int64_t now = now_mono_ms();
        if (ok) {
            write_ms_file(AA_WD_AOA_OK, now);
            mlog("AA_WD: AoaServicePrivate::aoaNotify(true) at %lldms", (long long)now);
            aa_wd_try_promote_live(now, "aoaNotify(true)");
        } else if (access(AA_WD_REPLUGGING, F_OK) != 0 &&
                   access(AA_WD_USB_READY, F_OK) == 0 &&
                   access(AA_WD_DISC, F_OK) != 0) {
            unlink(AA_WD_LIVE);
            unlink(AA_WD_LIVE_PID);
            unlink(AA_WD_USB_READY);
            unlink(AA_WD_AOA_OK);
            unlink(TARGET_MAC_PATH);
            set_bt_idle_flag(1);
            write_ms_file(AA_WD_CAR_USB_DISC, now);
            write_ms_file(AA_WD_DISC, now);
            write_ms_file(AA_WD_EVER_DISC, now);
            mlog("AA_WD: AoaServicePrivate::aoaNotify(false) while active -> car USB off, BT silenced");
            aa_wd_persist_note(0, "CAR_USB_DISC via aoaNotify(false)");
        }
    }
    if (g_real_aoa_notify) {
        g_real_aoa_notify(self, ok);
    }
}

void _ZN17AoaServicePrivate13ueventMsgProcEPKc(void *self, const char *msg) {
    if (!g_real_aoa_uevent) {
        g_real_aoa_uevent = (AoaUeventFn)dlsym(RTLD_NEXT, "_ZN17AoaServicePrivate13ueventMsgProcEPKc");
    }
    if (g_aa_mode && g_op_mode != MODE_AA_ONLY && msg) {
        if (strstr(msg, "USB_STATE=DISCONNECTED") != NULL) {
            /* Ignore self-induced disconnects during watchdog soft USB re-plug (H1 fix).
             * Classify as car USB disconnect (ignition OFF / unplug) ONLY when live AOA
             * was already active and FakeAuto has not already initiated Wi-Fi teardown. */
            if (access(AA_WD_REPLUGGING, F_OK) != 0 &&
                access(AA_WD_USB_READY, F_OK) == 0 &&
                access(AA_WD_DISC, F_OK) != 0) {
                int64_t now = now_mono_ms();
                unlink(AA_WD_LIVE);
                unlink(AA_WD_LIVE_PID);
                unlink(AA_WD_USB_READY);
                unlink(AA_WD_AOA_OK);
                unlink(TARGET_MAC_PATH);
                set_bt_idle_flag(1);
                write_ms_file(AA_WD_CAR_USB_DISC, now);
                write_ms_file(AA_WD_DISC, now);
                write_ms_file(AA_WD_EVER_DISC, now);
                mlog("AA_WD: USB_STATE=DISCONNECTED while AOA active -> car USB off (ignition off), BT silenced");
                aa_wd_persist_note(0, "CAR_USB_DISC via ueventMsgProc");
            }
        }
    }
    if (g_real_aoa_uevent) {
        g_real_aoa_uevent(self, msg);
    }
}

int switch_board_mode(int board, int mode) {
    if (!g_real_switch_board) {
        g_real_switch_board = (SwitchBoardFn)dlsym(RTLD_NEXT, "switch_board_mode");
    }
    if (g_aa_mode && g_op_mode != MODE_AA_ONLY && board == 1) {
        if (mode == 2) {
            /* C1 fix: phone Wi-Fi TCP connected ("Accept client ip") -> switching USB to device/MTP */
            if (access(AA_WD_CAR_USB_DISC, F_OK) != 0 && access(AA_WD_LIVE, F_OK) != 0) {
                int64_t now = now_mono_ms();
                write_ms_file(AA_WD_WIFI_UP, now);
                mlog("AA_WD: phone Wi-Fi TCP connected (switch_board_mode(1,2)) -> awaiting car USB AOA");
                aa_wd_persist_note(0, "WIFI_UP via switch_board_mode(1,2)");
                aa_wd_try_promote_live(now, "switch_board_mode(1,2)");
            }
        } else if (mode == 3) {
            uintptr_t ra = (uintptr_t)__builtin_return_address(0);
            if (ra >= ADDR_SD_FAKE_AUTO_EXIT_LO && ra < ADDR_SD_FAKE_AUTO_EXIT_HI) {
                int64_t now = now_mono_ms();
                /* Strategy B: always suppress active BT auto-dial after AA disconnect */
                set_bt_idle_flag(1);
                unlink(AA_WD_LIVE);
                unlink(AA_WD_LIVE_PID);
                unlink(AA_WD_WIFI_UP);
                unlink(AA_WD_USB_READY);
                unlink(AA_WD_AOA_OK);
                unlink(TARGET_MAC_PATH);
                if (access(AA_WD_CAR_USB_DISC, F_OK) != 0) {
                    /* Do not reset an already-running 8s Wi-Fi grace timer on flapping reconnects */
                    if (access(AA_WD_DISC, F_OK) != 0) {
                        write_ms_file(AA_WD_DISC, now);
                    }
                    write_ms_file(AA_WD_EVER_DISC, now);
                    int flaps = aa_wd_record_disconnect_flap(now);
                    if (flaps >= 3) {
                        write_ms_file(AA_WD_CAR_USB_DISC, now);
                        mlog("AA_WD: FakeAuto exit (0x%08x) flap=%d/60s -> forcing menu return",
                             (unsigned)ra, flaps);
                        aa_wd_persist_note(1, "FAKE_AUTO_EXIT flap=%d -> force menu", flaps);
                    } else {
                        mlog("AA_WD: AA disconnected via FakeAuto (0x%08x) flap=%d/60s -> 8s passive Wi-Fi grace (BT auto-dial blocked)",
                             (unsigned)ra, flaps);
                        aa_wd_persist_note(0, "FAKE_AUTO_EXIT (0x%08x) flap=%d -> 8s grace", (unsigned)ra, flaps);
                    }
                } else {
                    mlog("AA_WD: FakeAuto exit confirmed after car USB off (0x%08x)", (unsigned)ra);
                }
            }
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
        /* Hard gate after car USB disconnect (ignition OFF): refuse any stray BT AA session while rebooting */
        if (g_aa_mode && g_op_mode != MODE_AA_ONLY && access(AA_WD_CAR_USB_DISC, F_OK) == 0) {
            if (strncmp(msg, "JH", 2) == 0 || strncmp(msg, "AA", 2) == 0 ||
                strncmp(msg, "SI", 2) == 0 || strncmp(msg, "IB", 2) == 0) {
                mlog("AA_WD: blocked BT [%.20s] after car USB off", msg);
                return;
            }
        }
        /* Hard gate: while menu is in quiet ST_IDLE (or ST_DELETE_CONFIRM), block ALL incoming phone sessions! */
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
            v4_clean_device_name(msg + 2, clean, sizeof(clean));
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
            /* Never overwrite an active Android Auto session as CarPlay! */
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
                    return 8;
                } else if (g_target_proto == PROTO_AA) {
                    strcpy(val, "auto");
                    return 5;
                }
            }
            /* ST_PAIRING or ST_IDLE: accept both iPhone and Android */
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

int prop_set_int(const char *key, int val) {
    if (!g_real_prop_set_int) {
        g_real_prop_set_int = (PropSetIntFn)dlsym(RTLD_NEXT, "prop_set_int");
    }
    if (g_aa_mode && g_op_mode != MODE_AA_ONLY && key) {
        if (strcmp(key, "sys.auto.connect.state") == 0) {
            int64_t now = now_mono_ms();
            if (val == 2) {
                /* C1 fix: state=2 is set inside AOA callback 0x417eb0 (after aoaNotify), NOT Wi-Fi TCP accept */
                mlog("AA_WD: sys.auto.connect.state=2 (AOA callback)");
                aa_wd_try_promote_live(now, "state=2");
            } else if (val == 1) {
                mlog("AA_WD: Android BT connecting (sys.auto.connect.state=1)");
            }
        } else if (val == 1 && strcmp(key, "sys.usb.aoa.first.launcher") == 0) {
            /* C1 fix (post-autoExtApp path): stopAutoExtProcesss sets first.launcher=1 before rebuilding MTP */
            uintptr_t ra = (uintptr_t)__builtin_return_address(0);
            if (ra >= ADDR_SD_STOP_AUTO_EXT_LO && ra < ADDR_SD_STOP_AUTO_EXT_HI &&
                access(AA_WD_CAR_USB_DISC, F_OK) != 0 && access(AA_WD_LIVE, F_OK) != 0) {
                int64_t now = now_mono_ms();
                write_ms_file(AA_WD_WIFI_UP, now);
                mlog("AA_WD: phone Wi-Fi TCP connected via stopAutoExtProcesss (0x%08x) -> awaiting car USB AOA",
                     (unsigned)ra);
                aa_wd_persist_note(0, "WIFI_UP via stopAutoExtProcesss (0x%08x)", (unsigned)ra);
            }
        }
    }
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
            aa_wd_persist_note(0, "WRITE .next_boot_aa=[%s] (from menu)", aa_mac);
            FILE *f = fopen(NEXT_AA_FLAG, "w");
            if (f) {
                fprintf(f, "%s\n", aa_mac);
                fflush(f);
                fsync(fileno(f));
                fclose(f);
            }
        }
    }
    if (!g_real_prop_set_int) return -1;
    return g_real_prop_set_int(key, val);
}

/* Main-thread Force Display hook for Mazda CX-5 (replaces 0x00419230 getScreenModeFromInitMode) */
static int my_sd_getScreenModeFromInitMode(const int32_t *m) {
    if (!m) return 1;
    int type = m[0], prio = m[1], take = m[2], borrow = m[3];
    mlog("getScreenModeFromInitMode: type=%d prio=%d take=%d bro=%d state=%d",
         type, prio, take, borrow, g_state);

    if (!g_menu_failed && g_state == ST_IDLE && type == 1 && prio == 500 && take == 500) {
        *(volatile uint32_t *)ADDR_SD_BORROW_FLAG = 0;
        *(volatile uint32_t *)ADDR_SD_BORROW_REF = 0;
        mlog("FORCE_DISPLAY (main-thread): Mazda Home initMode -> returning 1 for showNativeUI()");
        return 1;
    }

    if (type == 1) {
        if (prio != 500) return 1;
        if (take == 100 || take == 500 || take == 1000) return 0;
        return 1;
    }
    if (type == 3) {
        if (prio != 500) return 1;
        if (borrow == 100 || borrow == 500 || borrow == 1000) return 0;
        return 1;
    }
    return 1;
}

/* Intercept _Z12send_commandPKc from libSdCommon.so to hold BT quiet during boot menu wait */
int _Z12send_commandPKc(const char *cmd) {
    if (!g_real_send_cmd) {
        g_real_send_cmd = (SendCmdFn)dlsym(RTLD_NEXT, "_Z12send_commandPKc");
    }
    if (!g_real_send_cmd) return -1;

    if (g_aa_mode && g_op_mode != MODE_AA_ONLY && cmd) {
        if (access(AA_WD_CAR_USB_DISC, F_OK) == 0) {
            if (strncmp(cmd, "AT#P1", 5) == 0 || strncmp(cmd, "AT#CC", 5) == 0) {
                mlog("AA_WD: suppressed %.5s after car USB disconnect (ignition off)", cmd);
                return 0;
            }
        } else if (access(AA_WD_DISC, F_OK) == 0) {
            if (strncmp(cmd, "AT#CC", 5) == 0) {
                mlog("AA_WD: suppressed AT#CC during 8s Wi-Fi passive grace");
                return 0;
            }
        }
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

    /* H3 fix: validate gen & state UNDER g_mu BEFORE mutating idle flag / target MAC / BT! */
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
        /* Passive pairing mode: BT is open & discoverable, do NOT actively dial any old phone */
        mlog("PAIRING MODE: discoverable as Mazda-wireless, waiting for new phone...");
        worker_leave();
        return NULL;
    }

    /* Active outbound reconnect (targeted by /tmp/.mazda_target_mac if saved device!) */
    if (g_commit_gen == my_gen) send_bt_raw("AT#CC\r\n");

    int matched_bt = 0;
    /* Wait up to 4.5s, retry once if target hasn't connected yet */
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

    /* Enforce 10.5s not-found timeout if BT never matched, or 25s total safety timeout if Wi-Fi/iAP2 stalls */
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
                /* BT connected! Extend total wait to 25s for Wi-Fi/iAP2 video takeover */
                max_steps = step + 28;
            }
        }
    }

    /* Check gen & mutate state UNDER g_mu BEFORE performing any side effects! */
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
        mlog("COMMIT TIMEOUT: [%s] did not enter live session -> returning to idle with hint", mac);
        set_bt_idle_flag(1);
        unlink(TARGET_MAC_PATH);
        if (unlink(NEXT_AA_FLAG) == 0) sync();
        if (g_commit_gen == my_gen) send_bt_raw("AT#CD\r\n");
        usleep(150000);
        if (g_commit_gen == my_gen) send_bt_raw("AT#P0\r\n");
    }
    return NULL;
}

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

/* ==================== Commander Knob Input Handling ==================== */

static void on_knob_direction(int dir) {
    pthread_mutex_lock(&g_mu);
    /* M2 fix: always disarm boot auto-connect before single-card early return */
    if (g_autoconn_armed) {
        g_autoconn_armed = 0;
        g_boot_autoconn_done = 1;
        g_dirty = 1;
        pthread_cond_signal(&g_cv);
        mlog("AUTO_CONNECT: cancelled by KNOB rotate");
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
            mlog("KNOB move: dir=%d state=%d -> selected=%d (%s)",
                 dir, g_state, next, g_rows[next].name);
            pthread_cond_signal(&g_cv);
        }
    } else if (cancelled_del) {
        pthread_cond_signal(&g_cv);
    }
    pthread_mutex_unlock(&g_mu);
}

static void disassoc_wifi_stas(void) {
    (void)system(
        "for s in $(wpa_cli -p /var/run/hostapd/ -i wlan0 list_sta 2>/dev/null); do "
        "wpa_cli -p /var/run/hostapd/ -i wlan0 disassociate \"$s\" >/dev/null 2>&1; "
        "done"
    );
}

static void *cancel_bt_worker(void *arg) {
    uint32_t my_gen = (uint32_t)(uintptr_t)arg;
    set_bt_idle_flag(1);
    unlink(TARGET_MAC_PATH);
    if (unlink(NEXT_AA_FLAG) == 0) sync();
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

static void on_knob_select(int down) {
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
        mlog("AUTO_CONNECT: cancelled by KNOB select");
    }
    if (g_cp_only_single_card) {
        if (down) {
            if (!g_pressed) {
                g_pressed = 1;
                g_press_down_ms = now_mono_ms(); /* M1 fix */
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
            trigger_cp_only_connect(0, "KNOB");
        }
        return;
    }

    if (down) {
        if (!g_pressed) {
            g_pressed = 1;
            g_press_down_ms = now_mono_ms();
            g_long_press_fired = 0;
            g_timeout_row = -1;
            if (g_state == ST_DELETE_CONFIRM && g_selected != g_delete_row) {
                g_state = ST_IDLE;
                g_delete_row = -1;
                g_delete_mac[0] = '\0';
            }
            g_dirty = 1;
            mlog("KNOB select DOWN (row=%d state=%d: %s)", g_selected, g_state, g_rows[g_selected].name);
            pthread_cond_signal(&g_cv);
        }
    } else {
        if (g_long_press_fired) {
            /* Consume release after 1.2s long-press triggered ST_DELETE_CONFIRM */
            g_long_press_fired = 0;
            g_pressed = 0;
            mlog("KNOB select UP consumed (long-press confirm active)");
        } else if (g_pressed && g_state == ST_DELETE_CONFIRM && g_selected == g_delete_row &&
                   g_delete_mac[0] != '\0') {
            /* Confirmed inline removal using snapshotted MAC! */
            snprintf(del_mac, sizeof(del_mac), "%s", g_delete_mac);
            g_pressed = 0;
            g_state = ST_IDLE;
            g_delete_row = -1;
            g_delete_mac[0] = '\0';
            g_active_row = -1;
            g_timeout_row = -1;
        } else if (g_pressed &&
                   (g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING) &&
                   g_selected == g_active_row) {
            /* In-place instant cancel: pressing the active spinning row (or active pairing row) aborts immediately! */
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
            mlog("KNOB select UP -> IN-PLACE CANCEL active row=%d -> ST_IDLE (gen=%u)",
                 g_selected, cancel_gen);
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
                mlog("KNOB select UP -> row=%d kind=%d mac=[%s] state=%d gen=%u",
                     idx, row->kind, row->mac, g_state, g_commit_gen);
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
        mlog("KNOB select UP -> CONFIRMED DELETE mac=[%s]", del_mac);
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

/* ==================== CarPlay HID Hook (sdDongle) ==================== */

static int my_sd_cmdHidMsgProcExt(void *dict, char *out_flag) {
    if (g_menu_failed) {
        return g_orig_cmd_hid ? g_orig_cmd_hid(dict, out_flag) : 0;
    }
    if (out_flag) *out_flag = 0;
    if (!dict || !g_screen_running) return 0;

    CFDictGetDataFn get_data = (CFDictGetDataFn)ADDR_SD_CF_DICT_GET_DATA;
    size_t len = 0;
    int err = 0;
    const uint8_t *hid = get_data(dict, (const void *)ADDR_SD_CFSTR_HID_REPORT, NULL, 0, &len, &err);
    if (!hid || len == 0) return 0;

    if (len >= 2 && len <= 4) {
        int select_down = (hid[0] & 0x01) ? 1 : 0;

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

        if (d != 0 && !select_down) {
            on_knob_direction(d > 0 ? 1 : -1);
        }
        if (select_down != g_prev_select) {
            g_prev_select = select_down;
            on_knob_select(select_down);
        }
    }
    return 0;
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

/*
 * Live CarPlay iOS device name capture (hooks AirPlayReceiverSessionStart at 0x00473930):
 * Reads exact live clientName from inStartInfo[0] and clientDeviceID (48-bit MAC) at inSession+0xc0,
 * updating mazda_devices.txt authoritatively even if iOS BT Classic only advertised generic "iPhone".
 */
static int my_sd_AirPlayReceiverSessionStart(void *inSession, const void *inStartInfo) {
    if (inSession && inStartInfo) {
        uint64_t dev_id = 0;
        memcpy(&dev_id, (const uint8_t *)inSession + 0xc0, sizeof(dev_id));
        const char *client_name = NULL;
        memcpy(&client_name, inStartInfo, sizeof(client_name));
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
                v4_clean_device_name(client_name, clean, sizeof(clean));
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

/* ==================== On-Device libsdvenc (x264) Encoder & Cache ==================== */

static void rgba_to_i420_fast(const uint8_t *rgba,
                              uint8_t *y_dst, int y_stride,
                              uint8_t *u_dst, int u_stride,
                              uint8_t *v_dst, int v_stride) {
    for (int y = 0; y < V4_H; y += 2) {
        const uint8_t *r0 = rgba + (size_t)y * V4_W * 4;
        const uint8_t *r1 = r0 + V4_W * 4;
        uint8_t *dy0 = y_dst + (size_t)y * (size_t)y_stride;
        uint8_t *dy1 = dy0 + y_stride;
        uint8_t *du  = u_dst + (size_t)(y >> 1) * (size_t)u_stride;
        uint8_t *dv  = v_dst + (size_t)(y >> 1) * (size_t)v_stride;
        for (int x = 0; x < V4_W; x += 2) {
            const uint8_t *p00 = r0 + x * 4;
            const uint8_t *p01 = p00 + 4;
            const uint8_t *p10 = r1 + x * 4;
            const uint8_t *p11 = p10 + 4;

            /* Fast path for pure black 2x2 blocks (70%+ of OLED screen!) */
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

/* Satisfy unused undefined symbol in factory libsdvenc.so when dlopen'd */
int g2d_RGB32ToYUV420Ext(void) { return -1; }

static int v4_preflight_libsdvenc_ex(int apply_patch) {
    if (!g_venc_dl) {
        g_venc_dl = dlopen("/usr/lib/libsdvenc.so", RTLD_LAZY | RTLD_LOCAL);
        if (!g_venc_dl) {
            mlog("V4 preflight: dlopen libsdvenc.so failed: %s", dlerror());
            return -1;
        }
        g_venc_new     = (VencNewFn)dlsym(g_venc_dl, "h264_soft_new_video_encoder_handle");
        g_venc_destroy = (VencDestroyFn)dlsym(g_venc_dl, "h264_soft_destroy_video_encoder_handle");
        g_x264_encode  = (X264EncodeFn)dlsym(g_venc_dl, "x264_encoder_encode");
        if (!g_venc_new || !g_x264_encode) {
            mlog("V4 preflight: missing libsdvenc symbols");
            return -1;
        }
    }
    uint32_t *prof_insn = (uint32_t *)((uintptr_t)g_venc_new + VENC_PROFILE_INSN_OFF);
    if (*prof_insn == VENC_PROFILE_HIGH_INSN) {
        if (!apply_patch) return 0;
        uintptr_t page = (uintptr_t)prof_insn & ~(uintptr_t)4095u;
        if (mprotect((void *)page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
            mlog("V4 preflight: mprotect libsdvenc failed errno=%d", errno);
            return -1;
        }
        *prof_insn = VENC_PROFILE_BASELINE_INSN;
        __builtin___clear_cache((char *)prof_insn, (char *)prof_insn + 4);
#ifdef SYS_cacheflush
        syscall(SYS_cacheflush, (void *)prof_insn, 4, 3);
#endif
        (void)mprotect((void *)page, 4096, PROT_READ | PROT_EXEC);
        mlog("V4 preflight: patched libsdvenc x264 profile 'high' -> 'baseline'");
    } else if (*prof_insn != VENC_PROFILE_BASELINE_INSN) {
        mlog("V4 preflight: unexpected libsdvenc profile insn 0x%08x -> aborting!", *prof_insn);
        return -1;
    }
    return 0;
}

static int v4_preflight_libsdvenc(void) {
    return v4_preflight_libsdvenc_ex(1);
}

static void v4_encoder_release_idle_ram(void) {
    if (g_venc_ctx) {
        if (g_venc_destroy) g_venc_destroy(g_venc_ctx);
        g_venc_ctx = NULL;
    }
    if (g_canvas) {
        free(g_canvas);
        g_canvas = NULL;
    }
}

static int v4_encoder_init(void) {
    if (!g_res_loaded) {
        if (v4_load_resources(&g_res, ASSETS_V4_PATH, FONT_V4_PATH) != 0) {
            mlog("V4 init: failed to load %s / %s", ASSETS_V4_PATH, FONT_V4_PATH);
            return -1;
        }
        g_res_loaded = 1;
    }
    if (v4_preflight_libsdvenc() != 0) return -1;
    if (!g_canvas) {
        g_canvas = (uint8_t *)malloc((size_t)V4_W * V4_H * 4);
        if (!g_canvas) return -1;
    }
    if (!g_venc_ctx) {
        g_venc_ctx = g_venc_new(V4_W, V4_H, V4_W, V4_H);
        if (!g_venc_ctx) {
            mlog("V4 init: h264_soft_new_video_encoder_handle failed");
            return -1;
        }
        uint8_t *s0 = (uint8_t *)g_venc_ctx;
        uint8_t *sps = *(uint8_t **)(s0 + 1264);
        int      sps_len = *(int *)(s0 + 1268);
        if (!sps || sps_len <= 0 || sps_len > 4096) {
            mlog("V4 init: invalid SPS/PPS ptr=%p len=%d", (void *)sps, sps_len);
            v4_encoder_release_idle_ram();
            return -1;
        }
        free(g_sps_pps);
        g_sps_pps = (uint8_t *)malloc((size_t)sps_len);
        if (!g_sps_pps) {
            v4_encoder_release_idle_ram();
            return -1;
        }
        memcpy(g_sps_pps, sps, (size_t)sps_len);
        g_sps_pps_len = sps_len;
        mlog("V4 encoder ready: SPS+PPS=%d bytes", g_sps_pps_len);
    }
    return 0;
}

static uint32_t make_frame_key(int cp_only, int focus, int pressed, int spinner_row,
                               int spinner_phase, int pairing, int timeout_row, int delete_row) {
    return ((uint32_t)(focus & 7) << 0) |
           ((uint32_t)(pressed & 1) << 3) |
           ((uint32_t)((spinner_row + 1) & 7) << 4) |
           ((uint32_t)(spinner_phase & 15) << 8) |
           ((uint32_t)(pairing & 1) << 12) |
           ((uint32_t)((timeout_row + 1) & 7) << 13) |
           ((uint32_t)((delete_row + 1) & 7) << 16) |
           ((uint32_t)(cp_only & 1) << 21);
}

static void clear_frame_cache(void) {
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
                                              int focus, int pressed, int spinner_row,
                                              int spinner_phase, int pairing, int timeout_row,
                                              int delete_row, int countdown_sec, int countdown_total) {
    uint32_t key = make_frame_key(single_card, focus, pressed, spinner_row, spinner_phase,
                                  pairing, timeout_row, delete_row);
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

    if ((!g_venc_ctx || !g_canvas) && v4_encoder_init() != 0) return NULL;
    if (!g_venc_ctx || !g_canvas) return NULL;
    int64_t t0 = now_mono_ms();

    if (single_card) {
        v4_render_cp_launch(g_canvas, &g_res, pressed,
                            spinner_row >= 0 ? 1 : 0, spinner_phase,
                            is_cd ? countdown_sec : 0, is_cd ? countdown_total : 0);
    } else {
        v4_render_frame(g_canvas, &g_res, rows, row_count,
                        focus, pressed, spinner_row, spinner_phase, pairing, timeout_row, delete_row,
                        is_cd ? countdown_sec : 0, is_cd ? countdown_total : 0);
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

    rgba_to_i420_fast(g_canvas, y_plane, y_stride, u_plane, u_stride, v_plane, v_stride);

    /* Force X264_TYPE_IDR (1) at pic_in+0 so every cached frame is a self-contained IDR keyframe! */
    *(int *)(pic_in + 0) = 1;
    /* Increment pic_in.i_pts (int64 at offset +16 inside x264_picture_t) */
    int64_t *pts_ptr = (int64_t *)(pic_in + 16);
    (*pts_ptr)++;

    uint8_t *nals = NULL;
    int i_nal = 0;
    uint8_t pic_out_buf[512];
    memset(pic_out_buf, 0, sizeof(pic_out_buf));

    int enc_bytes = g_x264_encode(x264_h, (void **)&nals, &i_nal, pic_in, pic_out_buf);
    if (enc_bytes <= 0 || !nals || i_nal <= 0) {
        mlog("V4 encode failed: ret=%d i_nal=%d", enc_bytes, i_nal);
        return NULL;
    }

    /* Strictly accept ONLY IDR slice NAL (type==5, stride 32 bytes per x264_nal_t) */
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
        mlog("V4 encode: no IDR NAL found (i_nal=%d)", i_nal);
        return NULL;
    }

    /* Normalize Annex-B start code to exact 4-byte 00 00 00 01!
     * CRITICAL: sdDongle video_fake_push_frame_cb (0x00430508) unconditionally
     * overwrites buf[0..3] with (len - 4). x264 emits a 3-byte start code
     * (00 00 01) for IDR slices after SEI (i_nal > 1), which caused buf[0..3]
     * overwrite to DESTROY the IDR NAL header byte (0x25/0x65)!
     */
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
        /* P2 fix: pin idle focus frames in slots 0..7 so spinner frames never evict them! */
        const int pin = 8;
        if (g_cache_next_evict < pin) g_cache_next_evict = pin;
        slot = g_cache_next_evict;
        g_cache_next_evict = pin + ((g_cache_next_evict - pin + 1) % (FRAME_CACHE_CAP - pin));
        free(g_cache[slot].data);
    }
    g_cache[slot].key  = key;
    g_cache[slot].data = copy;
    g_cache[slot].len  = final_len;

    if (g_cache_count <= 4) {
        mlog("V4 encoded frame #%d (key=0x%x): %d->%d bytes in %lldms (i_nal=%d raw=%02x %02x %02x %02x %02x norm=%02x %02x %02x %02x %02x)",
             g_cache_count, key, best_len, final_len, (long long)(now_mono_ms() - t0), i_nal,
             best_len > 0 ? best_data[0] : 0, best_len > 1 ? best_data[1] : 0,
             best_len > 2 ? best_data[2] : 0, best_len > 3 ? best_data[3] : 0,
             best_len > 4 ? best_data[4] : 0,
             copy[0], copy[1], copy[2], copy[3], final_len > 4 ? copy[4] : 0);
    }
    return &g_cache[slot];
}

/* ==================== ScreenRecord Override ==================== */

#define CUSTOM_SR_MAGIC 0x4D5A5352u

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
    memcpy(tmp, data, (size_t)len); /* ALWAYS copy: video_fake_push_frame_cb encrypts in-place! */
    /* Zero-pad 128 bytes past len: sdDongle findH264StartCode (0x42c178) has an OOB bug
     * (end = offset + total_len - 4) that scans past len on SPS+PPS! */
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
    mlog("ScreenRecord V4.1 thread started (%dx%d @ %dfps, rows=%d)",
         p->width, p->height, p->fps, g_row_count);
    g_screen_running = 1;

    if (!g_sps_pps && v4_encoder_init() != 0) {
        /* H1 fix: never mutate g_active (dtor identifies CustomScreenPriv via magic) */
        mlog("ScreenRecord V4.5: v4_encoder_init failed -> FAIL-OPEN unlocking BT!");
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
        mlog("ScreenRecord V4.5: cleared H.264 cache on session start (ver=%u rows=%d)",
             local_ver, local_row_count);
    }

    send_h264_buf(p->cb, g_sps_pps, g_sps_pps_len, 1);
    int init_spin = (single_card && (g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING)) ? 0 : -1;
    const CachedFrame *f0 = get_or_encode_frame(single_card, local_rows, local_row_count,
                                                init_sel, 0, init_spin, 0, 0, -1, -1,
                                                init_cd_sec, init_cd_total);
    if (f0) send_h264_buf(p->cb, f0->data, f0->len, 0);
    int64_t last_send_ms = now_mono_ms();

    /* Gently warm remaining idle frames (including Row 0 idle for 0ms countdown cancel!) */
    if (!single_card) {
        for (int i = 0; i < local_row_count && !p->stop; i++) {
            if (i != init_sel || init_cd_sec > 0) {
                usleep(80000);
                if (!p->stop && g_rows_version == local_ver) {
                    (void)get_or_encode_frame(0, local_rows, local_row_count, i, 0, -1, 0, 0, -1, -1, 0, 0);
                }
            }
        }
    }

    int spinner_idx = 0;

    while (!p->stop) {
        int focus, pressed, active_row, pairing, timeout_row, delete_row, holding_del_cand, wait_ms;
        int stop_bt_for_del = 0;
        int autoconn_active = 0;
        int fire_cp_autoconn = 0;
        uint32_t fire_cp_gen = 0;
        int cd_sec = 0, cd_total = 0;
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

        /* 1.2s long-press detection while finger is still held on a saved device row */
        if (!single_card && g_pressed && !g_long_press_fired && g_state != ST_DELETE_CONFIRM) {
            int sel = g_selected;
            if (sel >= 0 && sel < g_row_count &&
                (g_rows[sel].kind == ROW_DEVICE_CP || g_rows[sel].kind == ROW_DEVICE_AA)) {
                if (now - g_press_down_ms >= 1200) {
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
        active_row  = single_card
                          ? ((g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING) ? 0 : -1)
                          : ((g_state == ST_CONNECTING_DEV || g_state == ST_PAIRING) ? g_active_row : -1);
        pairing     = (g_state == ST_PAIRING) ? 1 : 0;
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
            mlog("ScreenRecord V4.5: cleared H.264 cache after device list update (ver=%u rows=%d)",
                 local_ver, local_row_count);
        }

        int phase = 0;
        if (holding_del_cand) {
            wait_ms = 60;
        } else if (active_row >= 0) {
            /* 6 crisp spinner phases (2-spoke step @ 110ms) = silky smooth & ultra-low cache cost */
            phase = (spinner_idx % 6) * 2;
            spinner_idx++;
            wait_ms = 110;
        } else if (delete_row >= 0) {
            wait_ms = 250;
        } else {
            wait_ms = (timeout_row >= 0) ? 350 : (autoconn_active ? 200 : 500);
        }

        const CachedFrame *fr = get_or_encode_frame(single_card, local_rows, local_row_count,
                                                    focus, pressed, active_row, phase,
                                                    pairing, timeout_row, delete_row,
                                                    cd_sec, cd_total);

        int64_t elapsed = now_mono_ms() - last_send_ms;
        if (elapsed < 33 && !p->stop) {
            usleep((useconds_t)(33 - elapsed) * 1000u);
        }

        if (fr && !p->stop) {
            send_h264_buf(p->cb, fr->data, fr->len, 0);
            last_send_ms = now_mono_ms();
        }

        if (!p->stop && active_row < 0 && delete_row < 0 && !pressed && g_venc_ctx &&
            (now_mono_ms() - g_last_encode_ms >= 12000)) {
            v4_encoder_release_idle_ram();
            mlog("ScreenRecord V4.3: released idle x264+canvas RAM (12s idle)");
        }

        if (!p->stop) {
            sleep_monotonic_interruptible(wait_ms, &p->stop, 1);
        }
    }

    g_screen_running = 0;
    mlog("ScreenRecord V4.1 thread stopped");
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
    /* M4 fix: leaving menu screen (OEM Home/reverse cam) cancels pending boot auto-connect */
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
    /* Free ~8-15 MiB x264 context & 2.4 MiB RGBA canvas while live CarPlay runs; keep small IDR cache! */
    v4_encoder_release_idle_ram();
}

static void custom_sr_init(void *self, void *cb, int w, int h, int fps) {
    if (!g_active || g_menu_failed) {
        RealSRInitFn real_fn = (RealSRInitFn)dlsym(RTLD_NEXT, "_ZN12ScreenRecordC1EP22IScreenRecordCallbacksiii");
        if (real_fn) real_fn(self, cb, w, h, fps);
        return;
    }
    ensure_cond_monotonic();

    /* Always reload device list from disk so newly paired phones or Web Admin edits show immediately */
    reload_menu_rows_safe();

    /* H1 fix: initialize encoder synchronously BEFORE allocating CustomScreenPriv so failure falls back cleanly! */
    if (!g_sps_pps && v4_encoder_init() != 0) {
        mlog("ScreenRecord V4.5: synchronous v4_encoder_init failed -> clean fallback to stock ScreenRecord!");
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
    g_prev_select = 0;
    was_single_card = g_cp_only_single_card;
    /* H2 fix: reset on return from live session OR if CONNECTING lost its worker */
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
            mlog("ScreenRecord V4.5: CP_ONLY fallback post-session -> open CarPlay discovery (gen=%u)", ret_gen);
            trigger_cp_only_connect(1, "POST_LIVE");
        } else {
            mlog("ScreenRecord V4.5: reset to quiet idle on session start (gen=%u)", ret_gen);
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

__attribute__((constructor))
static void mazda_menu_init(void) {
    char exe[256] = {0};
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    unsetenv("LD_PRELOAD");
    if (n <= 0 || strstr(exe, "sdDongle") == NULL) {
        g_active = 0;
        g_aa_mode = 0;
        return;
    }

    ensure_cond_monotonic();
    ensure_log_atfork();
    ensure_log_symlink();
    load_dongle_config();

    int lt = read_link_type_file();
    if (lt != 0 || g_op_mode == MODE_AA_ONLY) {
        g_active = 0;
        g_aa_mode = 1;
        g_aa_parent_pid = getpid();
        set_bt_idle_flag(0);
        aa_wd_clear_all_files();
        if (g_op_mode == MODE_AA_ONLY) {
            mlog("libmazda_menu V4.5: mode=aa_only (link_type=%d) -> AA Watchdog DISABLED", lt);
            return;
        }
        mlog("libmazda_menu V4.5: sdDongle link_type=%d (live AA mode) -> AA Watchdog ACTIVE", lt);
        pthread_t th;
        if (pthread_create(&th, NULL, aa_watchdog_thread, NULL) == 0) {
            pthread_detach(th);
        }
        return;
    }

    /* Preflight ALL dependencies BEFORE enabling custom menu so any failure safely falls back to factory UI! */
    if (v4_load_resources(&g_res, ASSETS_V4_PATH, FONT_V4_PATH) != 0) {
        mlog("libmazda_menu V4.3: resource validation failed -> FAIL-OPEN to factory UI");
        set_bt_idle_flag(0);
        return;
    }
    g_res_loaded = 1;

    if (v4_preflight_libsdvenc_ex(0) != 0) {
        mlog("libmazda_menu V4.5: libsdvenc preflight check failed -> FAIL-OPEN to factory UI");
        v4_free_resources(&g_res);
        g_res_loaded = 0;
        set_bt_idle_flag(0);
        return;
    }

    /* Build relocated prologue stubs in one RX page (HID fail-open + AirPlay live-name sync) */
    uint32_t *stubs = (uint32_t *)mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stubs == MAP_FAILED) {
        mlog("libmazda_menu V4.5: mmap stubs failed -> FAIL-OPEN to factory UI");
        v4_free_resources(&g_res);
        g_res_loaded = 0;
        set_bt_idle_flag(0);
        return;
    }
    {
        /* Stub 0: cmdHidMsgProcExt (0x42f678..0x42f688 -> resume 0x42f688) */
        uint32_t *hid_stub = &stubs[0];
        hid_stub[0] = 0x3c190042u;    /* lui   t9, 0x0042 */
        hid_stub[1] = 0x3739f678u;    /* ori   t9, t9, 0xf678 */
        hid_stub[2] = EXPECTED_SD_HID0;
        hid_stub[3] = EXPECTED_SD_HID1;
        hid_stub[4] = EXPECTED_SD_HID2;
        hid_stub[5] = EXPECTED_SD_HID3;
        hid_stub[6] = 0x3c190042u;    /* lui   t9, 0x0042 */
        hid_stub[7] = 0x3739f688u;    /* ori   t9, t9, 0xf688 */
        hid_stub[8] = 0x03200008u;    /* jr    t9 */
        hid_stub[9] = 0x00000000u;    /* nop */

        /* Stub 1: AirPlayReceiverSessionStart (0x473930..0x473940 -> resume 0x473940 via dead $v0) */
        uint32_t *ap_stub = &stubs[16];
        ap_stub[0] = 0x3c190047u;     /* lui   t9, 0x0047 */
        ap_stub[1] = 0x37393930u;     /* ori   t9, t9, 0x3930 */
        ap_stub[2] = EXPECTED_SD_AP0; /* lui   gp, 0x0010 */
        ap_stub[3] = EXPECTED_SD_AP1; /* addiu gp, gp, -0x5800 */
        ap_stub[4] = EXPECTED_SD_AP2; /* addu  gp, gp, t9 */
        ap_stub[5] = EXPECTED_SD_AP3; /* lw    t9, -0x7e50(gp) */
        ap_stub[6] = 0x3c020047u;     /* lui   v0, 0x0047 */
        ap_stub[7] = 0x34423940u;     /* ori   v0, v0, 0x3940 */
        ap_stub[8] = 0x00400008u;     /* jr    v0 */
        ap_stub[9] = 0x00000000u;     /* nop */

        __builtin___clear_cache((char *)stubs, (char *)stubs + 128);
#ifdef SYS_cacheflush
        syscall(SYS_cacheflush, (void *)stubs, 128, 3);
#endif
        (void)mprotect(stubs, 4096, PROT_READ | PROT_EXEC);
        g_orig_cmd_hid  = (OrigCmdHidFn)hid_stub;
        g_orig_ap_start = (OrigApStartFn)ap_stub;
    }

    /* M2 fix: verify BOTH core trampolines and page writability BEFORE patching either one, restoring on failure! */
    static const uint32_t exp_hid[4] = { EXPECTED_SD_HID0, EXPECTED_SD_HID1, EXPECTED_SD_HID2, EXPECTED_SD_HID3 };
    static const uint32_t exp_gsm[4] = { EXPECTED_SD_GSM0, EXPECTED_SD_GSM1, EXPECTED_SD_GSM2, EXPECTED_SD_GSM3 };
    static const uint32_t exp_ap[4]  = { EXPECTED_SD_AP0,  EXPECTED_SD_AP1,  EXPECTED_SD_AP2,  EXPECTED_SD_AP3  };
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
        v4_preflight_libsdvenc_ex(1) != 0) {
        int hid_restored = 1;
        if (sites_ok) {
            hid_restored = (restore_site(ADDR_SD_CMD_HID_PROC_EXT, saved_hid) == 0);
            (void)restore_site(ADDR_SD_GET_SCREEN_MODE, saved_gsm);
        }
        g_menu_failed = 1;
        mlog("libmazda_menu V4.5: trampoline/encoder install failed -> FAIL-OPEN to factory UI");
        if (hid_restored) {
            g_orig_cmd_hid = NULL;
            g_orig_ap_start = NULL;
            munmap(stubs, 4096);
        }
        v4_free_resources(&g_res);
        g_res_loaded = 0;
        set_bt_idle_flag(0);
        return;
    }

    /* Live CarPlay iOS device name sync: hook AirPlayReceiverSessionStart (0x00473930) */
    if (g_orig_ap_start &&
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

    reload_menu_rows_safe();
    mlog("libmazda_menu V4.5: ACTIVE in %s (MZ19 mode=%s autoconn=%ds rows=%d)",
         exe, op_mode_name(g_op_mode), g_autoconn_delay_s, g_row_count);
}
