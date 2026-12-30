#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
 * Installed at /usr/data/lib/sdsdk (copied to /tmp/bin/sdsdk by /etc/init.d/S31load_bt_modules).
 * 1. Ensures Bluetooth & Wi-Fi identity properties are set to "Lexus-wireless".
 * 2. On first RX350 install (once only via /usr/data/.rx350_name_v1), removes stale
 *    /usr/data/sd/sd.db so sdsdk regenerates its local name from "Lexus-wireless"
 *    instead of keeping factory "smartBox-XXXX".
 * 3. Preloads /usr/data/lib/librx350_name.so and execs pristine /usr/bin/sdsdk.
 */
static void write_prop_if_diff(const char *prop, const char *val) {
    char path[128];
    snprintf(path, sizeof(path), "/usr/data/property/%s", prop);
    char cur[64] = {0};
    FILE *f = fopen(path, "r");
    if (f) {
        size_t n = fread(cur, 1, sizeof(cur) - 1, f);
        fclose(f);
        while (n > 0 && (cur[n - 1] == '\n' || cur[n - 1] == '\r')) cur[--n] = '\0';
        if (strcmp(cur, val) == 0) return;
    }
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "setprop %s \"%s\" >/dev/null 2>&1", prop, val);
    (void)system(cmd);
    FILE *wf = fopen(path, "w");
    if (wf) {
        fputs(val, wf);
        fflush(wf);
        fsync(fileno(wf));
        fclose(wf);
    }
}

int main(int argc, char **argv) {
    (void)argc;
    write_prop_if_diff("persist.bt.vendor.name", "Lexus-wireless");
    write_prop_if_diff("persist.product.name", "Lexus-wireless");
    write_prop_if_diff("persist.allname.btname", "Lexus-wireless");

    if (access("/usr/data/.rx350_name_v1", F_OK) != 0) {
        unlink("/usr/data/sd/sd.db");
        int fd = open("/usr/data/.rx350_name_v1", O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
    }

    if (access("/usr/data/lib/librx350_name.so", R_OK) == 0) {
        setenv("LD_PRELOAD", "/usr/data/lib/librx350_name.so", 1);
    }
    execv("/usr/bin/sdsdk", argv);
    return 127;
}
