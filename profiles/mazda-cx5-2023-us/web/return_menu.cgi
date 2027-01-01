#!/bin/sh
export PATH=/usr/sbin:/usr/bin:/sbin:/bin

if [ "$REQUEST_METHOD" != "POST" ]; then
  printf "Status: 405 Method Not Allowed\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
  printf '{"ok":false,"error":"POST required"}\n'
  exit 0
fi

case "$HTTP_HOST" in
  192.168.18.9|192.168.18.9:80) ;;
  *)
    printf "Status: 403 Forbidden\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
    printf '{"ok":false,"error":"invalid host"}\n'
    exit 0
    ;;
esac

if [ -n "$HTTP_ORIGIN" ] && [ "$HTTP_ORIGIN" != "http://${HTTP_HOST}" ]; then
  printf "Status: 403 Forbidden\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
  printf '{"ok":false,"error":"origin mismatch"}\n'
  exit 0
fi

printf "Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
CFG="/usr/data/dongle_config.txt"
CUR_DELAY="0"
if [ -f "$CFG" ]; then
  D=$(sed -n 's/^autoconn_delay=\([0-9]*\)$/\1/p' "$CFG" | head -n 1)
  case "$D" in 0|5|10|15|20|30) CUR_DELAY="$D" ;; esac
fi
TMP="${CFG}.tmp.$$"
if printf 'mode=menu\nautoconn_delay=%s\n' "$CUR_DELAY" > "$TMP" && mv "$TMP" "$CFG"; then
  :
else
  rm -f "$TMP"
fi
rm -f /usr/data/.next_boot_aa /tmp/.mazda_target_mac /tmp/.mazda_bt_idle \
      /usr/data/property/persist.suding.connect.type \
      /tmp/.aa_wd_live /tmp/.aa_wd_live_pid /tmp/.aa_wd_disc /tmp/.aa_wd_ever_disc \
      /tmp/.aa_wd_wifi_up /tmp/.aa_wd_aoa_ok /tmp/.aa_wd_usb_ready /tmp/.aa_wd_car_usb_disc \
      /tmp/.aa_wd_replugging /tmp/.aa_wd_flap
setprop persist.sys.link.type 0 >/dev/null 2>&1
printf '0' > /usr/data/property/persist.sys.link.type 2>/dev/null
sync
printf '{"ok":true,"action":"return_menu"}\n'
if command -v setsid >/dev/null 2>&1; then
  setsid sh -c 'sleep 1; /sbin/reboot' </dev/null >/dev/null 2>&1 &
else
  (sleep 1; /sbin/reboot) </dev/null >/dev/null 2>&1 &
fi
