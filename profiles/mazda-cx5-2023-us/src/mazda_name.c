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

/*
 * Preloaded on /usr/bin/sdsdk only (V4.0).
 * 1. Prevents sdsdk from appending the 4-char MAC suffix (e.g. "FC4F") to "Mazda-wireless",
 *    so BOTH Bluetooth device name and Wi-Fi SSID are cleanly "Mazda-wireless".
 * 2. Patches sdsdk's HCI_Write_Class_of_Device (0x0c24) at 0x0041847c from
 *    0x240408 (Hands-Free) -> 0x240420 (AUDIO_VIDEO_CAR_AUDIO) so Android displays
 *    a Car icon in Bluetooth settings.
 * 3. Hooks sdsdk's AT#CC handler (0x004110d0) and hfp_auto_connect callback (0x004103ac):
 *    when /tmp/.mazda_target_mac contains a 12-hex-char MAC address, invokes sdsdk's
 *    native do_connect_device (0x00412fd0) to actively initiate Bluetooth connection
 *    directly to that specific paired device!
 */

#define LOG_PATH                "/tmp/mazda_menu.log"
#define LOG_ROTATE_PATH         "/tmp/mazda_menu.log.1"
#define LOG_MAX_BYTES           65536
#define TARGET_MAC_PATH         "/tmp/.mazda_target_mac"
#define BT_IDLE_FLAG_PATH       "/tmp/.mazda_bt_idle"

#define ADDR_SDSDK_COD_LI       0x0041847cu
#define EXPECTED_COD_INSN       0x24020008u /* li v0, 0x08 (Hands-Free) */
#define PATCHED_COD_INSN        0x24020020u /* li v0, 0x20 (Car Audio -> CoD 0x240420) */

/* Force HCI_Remote_Name_Request (0x0419) on every BT reconnect even when sd.db has a cached name */
#define ADDR_SDSDK_NAME_SKIP    0x0040ebccu
#define EXPECTED_NAME_SKIP      0x1040001fu /* beqz $v0, 0x40ec4c */
#define PATCHED_NAME_SKIP       0x1000001fu /* b    0x40ec4c (always refresh remote BT name) */

#define ADDR_SDSDK_CANCEL_TIMER 0x00410814u /* void cancel_autoconn_timer(void) */
#define ADDR_SDSDK_CONNECT_MAC  0x00412fd0u /* int do_connect_device(const char *mac12, int len) */
#define ADDR_SDSDK_AT_CC        0x004110d0u /* void at_cc_handler(void) */
#define ADDR_SDSDK_HFP_AUTOCONN 0x004103acu /* void hfp_auto_conn_cb(void *arg) */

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
    fprintf(f, "[%ld.%03ld] libmazda_name: %s\n", (long)ts.tv_sec, ts.tv_nsec / 1000000L, msg);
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
    /* M4 fix: always cancel pending autoconn timer just like original AT#CC prologue */
    CancelTimerFn cancel_timer = (CancelTimerFn)ADDR_SDSDK_CANCEL_TIMER;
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
        ConnectByMacFn fn = (ConnectByMacFn)ADDR_SDSDK_CONNECT_MAC;
        fn(s_mac, 12);
        return;
    }
    if (g_orig_at_cc) {
        g_orig_at_cc();
    }
}

static void my_hfp_autoconn_handler(void *arg) {
    CancelTimerFn cancel_timer = (CancelTimerFn)ADDR_SDSDK_CANCEL_TIMER;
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
        ConnectByMacFn fn = (ConnectByMacFn)ADDR_SDSDK_CONNECT_MAC;
        fn(s_mac, 12);
        return;
    }
    if (g_orig_hfp_auto) {
        g_orig_hfp_auto(arg);
    }
}

static int install_jmp_trampoline(uintptr_t addr, const uint32_t *exp, int exp_cnt, void *target_fn, const char *label) {
    uint32_t *fn = (uint32_t *)addr;
    for (int i = 0; i < exp_cnt; i++) {
        if (fn[i] != exp[i]) {
            char buf[128];
            snprintf(buf, sizeof(buf), "%s skipped at 0x%08X+%d: got %08X want %08X",
                     label, (unsigned)addr, i * 4, fn[i], exp[i]);
            nlog(buf);
            return -1;
        }
    }
    uintptr_t page = addr & ~(uintptr_t)4095u;
    if (mprotect((void *)page, 8192, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        char buf[96];
        snprintf(buf, sizeof(buf), "%s mprotect failed errno=%d", label, errno);
        nlog(buf);
        return -1;
    }
    uint32_t target = (uint32_t)(uintptr_t)target_fn;
    fn[0] = 0x3c190000u | ((target >> 16) & 0xffffu); /* lui $t9, hi */
    fn[1] = 0x37390000u | (target & 0xffffu);         /* ori $t9, $t9, lo */
    fn[2] = 0x03200008u;                              /* jr  $t9 */
    fn[3] = 0x00000000u;                              /* nop */
    flush_icache(fn, 16);
    (void)mprotect((void *)page, 8192, PROT_READ | PROT_EXEC);
    return 0;
}

static void install_bt_connect_hooks(void) {
    uint32_t *stubs = (uint32_t *)mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stubs == MAP_FAILED) {
        nlog("mmap RWX stubs failed");
        return;
    }

    /* Stub 0: original AT#CC prologue (0x4110d0..0x4110e0) using absolute jalr 0x410814 -> resume 0x4110e4 */
    uint32_t *s_cc = &stubs[0];
    s_cc[0]  = 0x27bdffd0u; /* addiu sp, sp, -48 */
    s_cc[1]  = 0xafb00028u; /* sw    s0, 40(sp) */
    s_cc[2]  = 0xafbf002cu; /* sw    ra, 44(sp) */
    s_cc[3]  = 0x3c190041u; /* lui   t9, 0x0041 */
    s_cc[4]  = 0x37390814u; /* ori   t9, t9, 0x0814 (cancel_autoconn_timer) */
    s_cc[5]  = 0x0320f809u; /* jalr  t9 */
    s_cc[6]  = 0x3c10004cu; /* lui   s0, 0x4c (delay slot!) */
    s_cc[7]  = 0x3c190041u; /* lui   t9, 0x0041 */
    s_cc[8]  = 0x373910e4u; /* ori   t9, t9, 0x10e4 */
    s_cc[9]  = 0x03200008u; /* jr    t9 */
    s_cc[10] = 0x00000000u; /* nop */

    /* Stub 1: original hfp_auto_conn prologue (0x4103ac..0x4103b8) -> resume 0x4103bc */
    uint32_t *s_auto = &stubs[16];
    s_auto[0] = 0x27bdff98u; /* addiu sp, sp, -104 */
    s_auto[1] = 0xafb00058u; /* sw    s0, 88(sp) */
    s_auto[2] = 0x3c10004cu; /* lui   s0, 0x4c */
    s_auto[3] = 0x8e021508u; /* lw    v0, 5384(s0) */
    s_auto[4] = 0x3c190041u; /* lui   t9, 0x0041 */
    s_auto[5] = 0x373903bcu; /* ori   t9, t9, 0x03bc */
    s_auto[6] = 0x03200008u; /* jr    t9 */
    s_auto[7] = 0x00000000u; /* nop */

    flush_icache(stubs, 128);
    (void)mprotect(stubs, 4096, PROT_READ | PROT_EXEC);
    g_orig_at_cc    = (OrigAtCcFn)s_cc;
    g_orig_hfp_auto = (OrigHfpAutoFn)s_auto;

    static const uint32_t exp_cc[5]   = { 0x27bdffd0u, 0xafb00028u, 0xafbf002cu, 0x0c104205u, 0x3c10004cu };
    static const uint32_t exp_auto[4] = { 0x27bdff98u, 0xafb00058u, 0x3c10004cu, 0x8e021508u };
    if (install_jmp_trampoline(ADDR_SDSDK_AT_CC, exp_cc, 5,
                               (void *)my_at_cc_handler, "sdsdk AT#CC") == 0) {
        nlog("installed AT#CC targeted-connect hook at 0x004110d0");
    }
    if (install_jmp_trampoline(ADDR_SDSDK_HFP_AUTOCONN, exp_auto, 4,
                               (void *)my_hfp_autoconn_handler, "sdsdk hfp_autoconn") == 0) {
        nlog("installed hfp_autoconn targeted-connect hook at 0x004103ac");
    }
}

char *strcat(char *dst, const char *src) {
    static char *(*real_strcat)(char *, const char *) = NULL;
    if (!real_strcat) {
        real_strcat = (char *(*)(char *, const char *))dlsym(RTLD_NEXT, "strcat");
    }
    /* Only drop the 4-hex-char MAC suffix appended by sdsdk to "Mazda-wireless" */
    if (strcmp(dst, "Mazda-wireless") == 0 && src[0] && src[1] && src[2] && src[3] && src[4] == '\0' &&
        isxdigit((unsigned char)src[0]) && isxdigit((unsigned char)src[1]) &&
        isxdigit((unsigned char)src[2]) && isxdigit((unsigned char)src[3])) {
        return dst;
    }
    return real_strcat(dst, src);
}

__attribute__((constructor))
static void mazda_name_init(void) {
    char exe[256] = {0};
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    unsetenv("LD_PRELOAD");
    if (n <= 0 || strstr(exe, "sdsdk") == NULL) {
        return;
    }

    /* 1. Patch CoD to Car Audio (0x240420) */
    uint32_t *insn = (uint32_t *)ADDR_SDSDK_COD_LI;
    if (*insn == EXPECTED_COD_INSN) {
        uintptr_t page = (uintptr_t)insn & ~(uintptr_t)4095u;
        if (mprotect((void *)page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
            *insn = PATCHED_COD_INSN;
            flush_icache(insn, 4);
            (void)mprotect((void *)page, 4096, PROT_READ | PROT_EXEC);
            nlog("patched sdsdk CoD at 0x0041847c: 0x240408 -> 0x240420 (Car Audio)");
        }
    }

    /* 2. Patch 0x0040ebcc so sdsdk refreshes remote BT name via HCI 0x0419 on every reconnect */
    uint32_t *name_insn = (uint32_t *)ADDR_SDSDK_NAME_SKIP;
    if (*name_insn == EXPECTED_NAME_SKIP) {
        uintptr_t page = (uintptr_t)name_insn & ~(uintptr_t)4095u;
        if (mprotect((void *)page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
            *name_insn = PATCHED_NAME_SKIP;
            flush_icache(name_insn, 4);
            (void)mprotect((void *)page, 4096, PROT_READ | PROT_EXEC);
            nlog("patched sdsdk remote-name refresh at 0x0040ebcc: beqz -> b (live BT name sync)");
        }
    }

    /* 3. Install targeted MAC connect hooks */
    install_bt_connect_hooks();
}
