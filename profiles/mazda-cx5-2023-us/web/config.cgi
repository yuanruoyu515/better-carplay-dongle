#!/bin/sh
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
CFG="/usr/data/dongle_config.txt"

read_cfg() {
  CUR_MODE="menu"
  CUR_DELAY="0"
  if [ -f "$CFG" ]; then
    M=$(sed -n 's/^mode=\([a-z_]*\)$/\1/p' "$CFG" | head -n 1)
    D=$(sed -n 's/^autoconn_delay=\([0-9]*\)$/\1/p' "$CFG" | head -n 1)
    case "$M" in menu|cp_only|aa_only) CUR_MODE="$M" ;; esac
    case "$D" in 0|5|10|15|20|30) CUR_DELAY="$D" ;; esac
  fi
}

read_cfg

if [ "$REQUEST_METHOD" = "GET" ]; then
  printf "Content-Type: application/json\r\nCache-Control: no-store, no-cache, must-revalidate, max-age=0\r\nPragma: no-cache\r\nExpires: 0\r\n\r\n"
  printf '{"mode":"%s","autoconn_delay":%s}\n' "$CUR_MODE" "$CUR_DELAY"
  exit 0
fi

if [ "$REQUEST_METHOD" != "POST" ]; then
  printf "Status: 405 Method Not Allowed\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
  printf '{"ok":false,"error":"GET or POST required"}\n'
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

NEW_MODE="$CUR_MODE"
NEW_DELAY="$CUR_DELAY"
DO_REBOOT="0"

case "&${QUERY_STRING}&" in
  *"&mode="*)
    REQ_M=$(printf '%s' "&${QUERY_STRING}&" | sed -n 's/.*&mode=\([^&]*\)&.*/\1/p')
    case "$REQ_M" in
      menu|cp_only|aa_only) NEW_MODE="$REQ_M" ;;
      *)
        printf "Status: 400 Bad Request\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
        printf '{"ok":false,"error":"invalid mode"}\n'
        exit 0
        ;;
    esac
    ;;
esac

case "&${QUERY_STRING}&" in
  *"&autoconn_delay="*)
    REQ_D=$(printf '%s' "&${QUERY_STRING}&" | sed -n 's/.*&autoconn_delay=\([^&]*\)&.*/\1/p')
    case "$REQ_D" in
      0|5|10|15|20|30) NEW_DELAY="$REQ_D" ;;
      *)
        printf "Status: 400 Bad Request\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
        printf '{"ok":false,"error":"invalid autoconn_delay"}\n'
        exit 0
        ;;
    esac
    ;;
esac

case "&${QUERY_STRING}&" in
  *"&reboot=1&"*) DO_REBOOT="1" ;;
esac

TMP="${CFG}.tmp.$$"
if printf 'mode=%s\nautoconn_delay=%s\n' "$NEW_MODE" "$NEW_DELAY" > "$TMP" && mv "$TMP" "$CFG"; then
  if [ "$NEW_MODE" = "aa_only" ]; then
    rm -f /usr/data/.next_boot_aa /tmp/.mazda_target_mac /tmp/.mazda_bt_idle
    if [ "$NEW_MODE" != "$CUR_MODE" ] || [ "$DO_REBOOT" = "1" ]; then
      rm -f /tmp/.aa_wd_live /tmp/.aa_wd_live_pid /tmp/.aa_wd_disc /tmp/.aa_wd_ever_disc \
            /tmp/.aa_wd_wifi_up /tmp/.aa_wd_aoa_ok /tmp/.aa_wd_usb_ready /tmp/.aa_wd_car_usb_disc \
            /tmp/.aa_wd_replugging /tmp/.aa_wd_flap
    fi
    setprop persist.sys.link.type 1 >/dev/null 2>&1
    setprop persist.suding.connect.type auto >/dev/null 2>&1
    printf '1' > /usr/data/property/persist.sys.link.type 2>/dev/null
    printf 'auto' > /usr/data/property/persist.suding.connect.type 2>/dev/null
  elif [ "$NEW_MODE" != "$CUR_MODE" ] || [ "$DO_REBOOT" = "1" ]; then
    rm -f /usr/data/.next_boot_aa /tmp/.mazda_target_mac \
          /usr/data/property/persist.suding.connect.type \
          /tmp/.aa_wd_live /tmp/.aa_wd_live_pid /tmp/.aa_wd_disc /tmp/.aa_wd_ever_disc \
          /tmp/.aa_wd_wifi_up /tmp/.aa_wd_aoa_ok /tmp/.aa_wd_usb_ready /tmp/.aa_wd_car_usb_disc \
          /tmp/.aa_wd_replugging /tmp/.aa_wd_flap
    setprop persist.sys.link.type 0 >/dev/null 2>&1
    printf '0' > /usr/data/property/persist.sys.link.type 2>/dev/null
  fi
  sync
else
  rm -f "$TMP"
  printf "Status: 500 Internal Server Error\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
  printf '{"ok":false,"error":"write failed"}\n'
  exit 0
fi

printf "Content-Type: application/json\r\nCache-Control: no-store, no-cache, must-revalidate, max-age=0\r\nPragma: no-cache\r\nExpires: 0\r\n\r\n"
printf '{"ok":true,"mode":"%s","autoconn_delay":%s,"reboot":%s}\n' "$NEW_MODE" "$NEW_DELAY" "$DO_REBOOT"

if [ "$DO_REBOOT" = "1" ]; then
  if command -v setsid >/dev/null 2>&1; then
    setsid sh -c 'sleep 1; /sbin/reboot' </dev/null >/dev/null 2>&1 &
  else
    (sleep 1; /sbin/reboot) </dev/null >/dev/null 2>&1 &
  fi
fi
