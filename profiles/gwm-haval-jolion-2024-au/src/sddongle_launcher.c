#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
 * Installed at /usr/data/lib/sdDongle (copied to /tmp/bin/sdDongle by /etc/init.d/S32carplay_init).
 * 1. Cleans up any stale recon binary (/usr/data/lib/sdDongle.orig) to maximize JFFS2 headroom.
 * 2. Applies one-time initial defaults (only on first install, never clobbering Web Admin settings)
 *    plus one-shot targeted AA boot handoff (/usr/data/.next_boot_aa).
 * 3. Overlays modern dark-mode Web Admin into /tmp/shttpd and swaps lighttpd safely
 *    (validates config with `lighttpd -tt` first and auto-falls back to /etc/lighttpd.conf on error!).
 * 4. Preloads /tmp/lib/libjolion_menu.so and execs /usr/data/lib/orig/sdDongle, or the dongle's own
 *    /usr/bin/sdDongle when the package was built with --device-fw (marker file /usr/data/lib/device_fw)
 *    (basename == "sdDongle" so S32carplay_init's `pidof sdDongle` watchdog always matches).
 */

static void apply_boot_config(void) {
    /* M3 fix: remove any stale recon1 flat backup so JFFS2 stays roomy */
    if (access("/usr/data/lib/orig/sdDongle", X_OK) == 0 &&
        access("/usr/data/lib/sdDongle.orig", F_OK) == 0) {
        unlink("/usr/data/lib/sdDongle.orig");
    }

    /* Always clear stale protocol lock so menu works cleanly on boot */
    unlink("/usr/data/property/persist.suding.connect.type");

    /* Older builds left a symlink here. Once this firmware is removed it dangles and breaks the stock log
     * export, so config.cgi?savelog=1 now copies the log in just before an export instead. */
    unlink("/usr/data/log/jolion_menu.log");

    /* Report this profile's version (not the stock pack's) in sys.system.version */
    (void)system("setprop sys.system.version \"JL2\" >/dev/null 2>&1");

    /* M5 fix: only apply recommended defaults ONCE on first Jolion install, preserving Web Admin edits! */
    if (access("/usr/data/.jolion_defaults_v1", F_OK) != 0) {
        (void)system(
            "setprop persist.sys.cp.showui 1 >/dev/null 2>&1; "
            "setprop persist.suding.wireless.carplay.force.display 1 >/dev/null 2>&1; "
            "setprop persist.sys.headunit.gps.disable 0 >/dev/null 2>&1"
        );
        int fd = open("/usr/data/.jolion_defaults_v1", O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
    }

    /* Check persistent operating mode (/usr/data/dongle_config.txt) */
    int is_aa_only = 0;
    {
        FILE *cf = fopen("/usr/data/dongle_config.txt", "r");
        if (cf) {
            char line[64];
            while (fgets(line, sizeof(line), cf)) {
                size_t len = strlen(line);
                while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
                if (strcmp(line, "mode=aa_only") == 0) {
                    is_aa_only = 1;
                    break;
                }
            }
            fclose(cf);
        }
    }

    if (is_aa_only) {
        unlink("/usr/data/.next_boot_aa");
        unlink("/tmp/.jolion_target_mac");
        unlink("/tmp/.jolion_bt_idle");
        (void)system("setprop persist.sys.link.type 1 >/dev/null 2>&1; setprop persist.suding.connect.type auto >/dev/null 2>&1; sync");
        FILE *pf = fopen("/usr/data/property/persist.sys.link.type", "w");
        if (pf) { fputs("1", pf); fflush(pf); fsync(fileno(pf)); fclose(pf); }
        FILE *cf2 = fopen("/usr/data/property/persist.suding.connect.type", "w");
        if (cf2) { fputs("auto", cf2); fflush(cf2); fsync(fileno(cf2)); fclose(cf2); }
    } else if (access("/usr/data/.next_boot_aa", F_OK) == 0) {
        char mac[32] = {0};
        FILE *f = fopen("/usr/data/.next_boot_aa", "r");
        if (f) {
            if (fgets(mac, sizeof(mac), f)) {
                size_t len = strlen(mac);
                while (len > 0 && (mac[len - 1] == '\n' || mac[len - 1] == '\r')) mac[--len] = '\0';
            }
            fclose(f);
        }
        unlink("/usr/data/.next_boot_aa");
        if (strlen(mac) == 12) {
            FILE *tf = fopen("/tmp/.jolion_target_mac", "w");
            if (tf) {
                fprintf(tf, "%s\n", mac);
                fclose(tf);
            }
        }
        (void)system("setprop persist.sys.link.type 1 >/dev/null 2>&1; sync");
        /* Ensure property file exists directly in case property_service flush lags (L5 fix) */
        FILE *pf = fopen("/usr/data/property/persist.sys.link.type", "w");
        if (pf) { fputs("1", pf); fflush(pf); fsync(fileno(pf)); fclose(pf); }
    } else {
        unlink("/tmp/.jolion_target_mac");
        (void)system("setprop persist.sys.link.type 0 >/dev/null 2>&1");
        FILE *pf = fopen("/usr/data/property/persist.sys.link.type", "w");
        if (pf) { fputs("0", pf); fflush(pf); fsync(fileno(pf)); fclose(pf); }
    }
}

static void deploy_web_admin_overlay(void) {
    if (access("/usr/data/lib/web/index.html", R_OK) != 0) return;
    /* H3 fix: validate config with lighttpd -tt before replacing, and auto-fallback to stock config if startup fails! */
    (void)system(
        "mkdir -p /tmp/shttpd/cgi-bin && "
        "cp -f /usr/data/lib/web/index.html /tmp/shttpd/index.html && "
        "for f in /etc/shttpd/*; do "
        "  base=$(basename \"$f\"); "
        "  [ \"$base\" = \"index.html\" ] && continue; "
        "  [ \"$base\" = \"cgi-bin\" ] && continue; "
        "  ln -sf \"$f\" \"/tmp/shttpd/$base\"; "
        "done && "
        "for f in /etc/shttpd/cgi-bin/*; do "
        "  base=$(basename \"$f\"); "
        "  ln -sf \"$f\" \"/tmp/shttpd/cgi-bin/$base\"; "
        "done; "
        "for f in devices.cgi return_menu.cgi config.cgi; do "
        "  if [ -f \"/usr/data/lib/web/$f\" ]; then "
        "    cp -f \"/usr/data/lib/web/$f\" \"/tmp/shttpd/cgi-bin/$f\" && chmod 755 \"/tmp/shttpd/cgi-bin/$f\"; "
        "  fi; "
        "done; "
        "sed 's|server.document-root.*|server.document-root = \"/tmp/shttpd\"|' /etc/lighttpd.conf > /tmp/lighttpd_jolion.conf && "
        "if lighttpd -tt -f /tmp/lighttpd_jolion.conf >/dev/null 2>&1; then "
        "  (i=0; while [ $i -lt 30 ]; do "
        "     if pidof lighttpd >/dev/null 2>&1; then break; fi; "
        "     sleep 1; i=$((i+1)); "
        "   done; "
        "   sleep 1; killall lighttpd 2>/dev/null; sleep 1; "
        "   lighttpd -f /tmp/lighttpd_jolion.conf; "
        "   sleep 1; "
        "   if ! pidof lighttpd >/dev/null 2>&1; then lighttpd -f /etc/lighttpd.conf; fi) & "
        "fi"
    );
}

int main(int argc, char **argv) {
    (void)argc;
    if (access("/tmp/.jolion_boot_done", F_OK) != 0) {
        int fd = open("/tmp/.jolion_boot_done", O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        apply_boot_config();
        deploy_web_admin_overlay();
    }

    /* The marker matters: a half-written package must never mix its libraries with the dongle's own sdDongle */
    const char *stock = access("/usr/data/lib/device_fw", F_OK) == 0 ? "/usr/bin/sdDongle" : "/usr/data/lib/orig/sdDongle";
    if (access(stock, X_OK) == 0) {
        if (access("/tmp/lib/libjolion_menu.so", R_OK) == 0) {
            setenv("LD_PRELOAD", "/tmp/lib/libjolion_menu.so", 1);
        } else if (access("/usr/data/lib/libjolion_menu.so", R_OK) == 0) {
            setenv("LD_PRELOAD", "/usr/data/lib/libjolion_menu.so", 1);
        }
        execv(stock, argv);
    }

    /* H2 fix: clean environment before falling back to stock /usr/bin/sdDongle so libraries never mismatch! */
    unsetenv("LD_PRELOAD");
    unsetenv("LD_LIBRARY_PATH");
    execv("/usr/bin/sdDongle", argv);
    return 127;
}
