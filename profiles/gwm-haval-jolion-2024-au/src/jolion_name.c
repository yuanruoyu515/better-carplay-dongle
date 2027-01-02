#define _GNU_SOURCE
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "fw_resolve.h"

/*
 * Preloaded on /usr/bin/sdsdk only. The places to patch are found at run time (common/fw_resolve.h), so this
 * works with any sdsdk build; anything not found is logged and left alone.
 * 1. Prevents sdsdk from appending the 4-hex-char MAC suffix to "Haval-wireless",
 *    so BOTH Bluetooth device name and Wi-Fi SSID are cleanly "Haval-wireless".
 * 2. Patches sdsdk's HCI_Write_Class_of_Device (0x0c24) from
 *    0x240408 (Hands-Free) -> 0x240420 (AUDIO_VIDEO_CAR_AUDIO) so Android displays
 *    a Car icon in Bluetooth settings.
 * 3. Hooks sdsdk's AT#CC handler and hfp_auto_connect callback:
 *    - When /tmp/.jolion_bt_idle exists, suppresses outbound auto-connect and cancels timer.
 *    - When /tmp/.jolion_target_mac contains a 12-hex-char MAC, invokes sdsdk's native
 *      do_connect_device directly to that paired device.
 */

#define LOG_PATH                "/tmp/jolion_menu.log"
#define LOG_ROTATE_PATH         "/tmp/jolion_menu.log.1"
#define LOG_MAX_BYTES           65536
#define TARGET_MAC_PATH         "/tmp/.jolion_target_mac"
#define BT_IDLE_FLAG_PATH       "/tmp/.jolion_bt_idle"

#define PATCHED_COD_INSN        0x24020020u /* li v0, 0x20 (Car Audio -> CoD 0x240420) */

static FwSdsdk g_sdk;

typedef void (*CancelTimerFn)(void);
typedef int  (*ConnectByMacFn)(const char *mac12, int len);
typedef void (*OrigAtCcFn)(void);
typedef void (*OrigHfpAutoFn)(void *arg);

static OrigAtCcFn    g_orig_at_cc = NULL;
static OrigHfpAutoFn g_orig_hfp_auto = NULL;

static void nlog(const char *msg) {
    struct stat st;
    if (stat(LOG_PATH, &st) == 0 && st.st_size >= LOG_MAX_BYTES) {
        rename(LOG_PATH, LOG_ROTATE_PATH);
    }
    FILE *f = fopen(LOG_PATH, "a");
    if (!f) return;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    fprintf(f, "[%ld.%03ld] libjolion_name: %s\n", (long)ts.tv_sec, ts.tv_nsec / 1000000L, msg);
    fclose(f);
}

static void flush_icache(void *addr, size_t len) {
    __builtin___clear_cache((char *)addr, (char *)addr + len);
#ifdef SYS_cacheflush
    syscall(SYS_cacheflush, addr, (int)len, 3);
#endif
}

static int read_target_mac(char out13[13]) {
    FILE *f = fopen(TARGET_MAC_PATH, "r");
    if (!f) return 0;
    char buf[32] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    if (n < 12) return 0;

    int j = 0;
    for (size_t i = 0; i < n && j < 12; i++) {
        unsigned char c = (unsigned char)buf[i];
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

static void my_at_cc_handler(void) {
    CancelTimerFn cancel_timer = (CancelTimerFn)g_sdk.cancel_timer;
    if (access(BT_IDLE_FLAG_PATH, F_OK) == 0) {
        cancel_timer();
        nlog("AT#CC suppressed (menu in quiet ST_IDLE)");
        return;
    }
    static char s_mac[13];
    if (read_target_mac(s_mac)) {
        cancel_timer();
        char logbuf[96];
        snprintf(logbuf, sizeof(logbuf), "AT#CC -> targeted BT connect [%s]", s_mac);
        nlog(logbuf);
        ConnectByMacFn fn = (ConnectByMacFn)g_sdk.connect_mac;
        fn(s_mac, 12);
        return;
    }
    if (g_orig_at_cc) {
        g_orig_at_cc();
    }
}

static void my_hfp_autoconn_handler(void *arg) {
    CancelTimerFn cancel_timer = (CancelTimerFn)g_sdk.cancel_timer;
    if (access(BT_IDLE_FLAG_PATH, F_OK) == 0) {
        cancel_timer();
        nlog("hfp_autoconn suppressed (menu in quiet ST_IDLE)");
        return;
    }
    static char s_mac[13];
    if (read_target_mac(s_mac)) {
        cancel_timer();
        char logbuf[96];
        snprintf(logbuf, sizeof(logbuf), "hfp_autoconn -> targeted BT connect [%s]", s_mac);
        nlog(logbuf);
        ConnectByMacFn fn = (ConnectByMacFn)g_sdk.connect_mac;
        fn(s_mac, 12);
        return;
    }
    if (g_orig_hfp_auto) {
        g_orig_hfp_auto(arg);
    }
}

static void patch_word(uintptr_t addr, uint32_t word, const char *label) {
    char buf[128];
    if (!addr) {
        snprintf(buf, sizeof(buf), "%s: not found in this sdsdk build, skipped", label);
    } else if (fw_protect(addr, 4, 1) != 0) {
        snprintf(buf, sizeof(buf), "%s: mprotect failed errno=%d", label, errno);
    } else {
        *(uint32_t *)addr = word;
        flush_icache((void *)addr, 4);
        (void)fw_protect(addr, 4, 0);
        snprintf(buf, sizeof(buf), "%s: patched at 0x%08x", label, (unsigned)addr);
    }
    nlog(buf);
}

static int install_jump(uintptr_t addr, void *target_fn, const char *label) {
    char buf[128];
    uint32_t *fn = (uint32_t *)addr;
    uint32_t target = (uint32_t)(uintptr_t)target_fn;
    if (fw_protect(addr, 16, 1) != 0) {
        snprintf(buf, sizeof(buf), "%s: mprotect failed errno=%d", label, errno);
        nlog(buf);
        return -1;
    }
    fn[0] = 0x3c190000u | (target >> 16);     /* lui $t9, hi */
    fn[1] = 0x37390000u | (target & 0xffffu); /* ori $t9, $t9, lo */
    fn[2] = 0x03200008u;                      /* jr  $t9 */
    fn[3] = 0x00000000u;                      /* nop */
    flush_icache(fn, 16);
    (void)fw_protect(addr, 16, 0);
    snprintf(buf, sizeof(buf), "%s: hooked at 0x%08x", label, (unsigned)addr);
    nlog(buf);
    return 0;
}

static void install_bt_connect_hooks(void) {
    /* Both handlers need to stop the timer and dial a given phone; one without the other would misbehave */
    if (!g_sdk.cancel_timer || !g_sdk.connect_mac || !g_sdk.at_cc || !g_sdk.hfp_autoconn) {
        char buf[160];
        snprintf(buf, sizeof(buf), "targeted connect: not found in this sdsdk build (%x/%x/%x/%x), stock auto-connect stays",
                 (unsigned)g_sdk.cancel_timer, (unsigned)g_sdk.connect_mac, (unsigned)g_sdk.at_cc, (unsigned)g_sdk.hfp_autoconn);
        nlog(buf);
        return;
    }
    uint32_t *stubs = (uint32_t *)mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stubs == MAP_FAILED) {
        nlog("mmap RWX stubs failed");
        return;
    }
    if (fw_make_stub(&stubs[0], g_sdk.at_cc, 64) < 0 || fw_make_stub(&stubs[FW_STUB_WORDS], g_sdk.hfp_autoconn, 64) < 0) {
        nlog("targeted connect: handler prologue cannot be moved, stock auto-connect stays");
        munmap(stubs, 4096);
        return;
    }
    flush_icache(stubs, 128);
    (void)mprotect(stubs, 4096, PROT_READ | PROT_EXEC);
    g_orig_at_cc    = (OrigAtCcFn)&stubs[0];
    g_orig_hfp_auto = (OrigHfpAutoFn)&stubs[FW_STUB_WORDS];
    (void)install_jump(g_sdk.at_cc, (void *)my_at_cc_handler, "AT#CC");
    (void)install_jump(g_sdk.hfp_autoconn, (void *)my_hfp_autoconn_handler, "hfp_autoconn");
}

char *strcat(char *dst, const char *src) {
    static char *(*real_strcat)(char *, const char *) = NULL;
    if (!real_strcat) {
        real_strcat = (char *(*)(char *, const char *))dlsym(RTLD_NEXT, "strcat");
    }
    if (strcmp(dst, "Haval-wireless") == 0 &&
        src[0] && src[1] && src[2] && src[3] && src[4] == '\0' &&
        isxdigit((unsigned char)src[0]) && isxdigit((unsigned char)src[1]) &&
        isxdigit((unsigned char)src[2]) && isxdigit((unsigned char)src[3])) {
        return dst;
    }
    return real_strcat(dst, src);
}

__attribute__((constructor))
static void jolion_name_init(void) {
    char exe[256] = {0};
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    unsetenv("LD_PRELOAD");
    if (n <= 0 || strstr(exe, "sdsdk") == NULL) {
        return;
    }

    fw_resolve_sdsdk(&g_sdk);
    patch_word(g_sdk.cod_insn, PATCHED_COD_INSN, "Class of Device -> Car Audio (0x240420)");
    /* beqz -> b: refresh the phone's Bluetooth name (HCI 0x0419) on every reconnect */
    patch_word(g_sdk.name_skip_insn,
               g_sdk.name_skip_insn ? 0x10000000u | (*(uint32_t *)g_sdk.name_skip_insn & 0xffffu) : 0, "remote name refresh");
    install_bt_connect_hooks();
}
