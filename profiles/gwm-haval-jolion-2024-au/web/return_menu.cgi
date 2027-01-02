#!/bin/sh
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
AP_IP=$(cat /usr/data/property/persist.sys.wifi.ip.addr 2>/dev/null | tr -d '\r\n')
[ -z "$AP_IP" ] && AP_IP=$(getprop persist.sys.wifi.ip.addr 2>/dev/null | tr -d '\r\n')
[ -z "$AP_IP" ] && [ -n "$SERVER_ADDR" ] && [ "$SERVER_ADDR" != "0.0.0.0" ] && AP_IP="$SERVER_ADDR"
[ -z "$AP_IP" ] && AP_IP="192.168.1.101"

if [ "$REQUEST_METHOD" != "POST" ]; then
  printf "Status: 405 Method Not Allowed\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
  printf '{"ok":false,"error":"POST required"}\n'
  exit 0
fi

if [ "$HTTP_HOST" != "$AP_IP" ] && [ "$HTTP_HOST" != "${AP_IP}:80" ]; then
  printf "Status: 403 Forbidden\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
  printf '{"ok":false,"error":"invalid host"}\n'
  exit 0
fi

if [ -n "$HTTP_ORIGIN" ] && [ "$HTTP_ORIGIN" != "http://${HTTP_HOST}" ]; then
  printf "Status: 403 Forbidden\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
  printf '{"ok":false,"error":"origin mismatch"}\n'
  exit 0
fi

printf "Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n"
CFG="/usr/data/dongle_config.txt"
CUR_DELAY="0"
if [ -f "$CFG" ]; then
  D=$(sed -n '/^autoconn_delay=[0-9]*$/{s/^autoconn_delay=//p;q;}' "$CFG")
  case "$D" in 0|5|10|15|20|30) CUR_DELAY="$D" ;; esac
fi
KEEP_SYNC=""
if [ -f "$CFG" ]; then
  KEEP_SYNC=$(sed -n '/^ap_name_sync=[01]$/{s/^ap_name_sync=//p;q;}' "$CFG")
fi
write_cfg() {
  printf 'mode=%s\nautoconn_delay=%s\n' "$1" "$2" || return 1
  if [ -n "$KEEP_SYNC" ]; then printf 'ap_name_sync=%s\n' "$KEEP_SYNC" || return 1; fi
}
TMP="${CFG}.tmp.$$"
if write_cfg menu "$CUR_DELAY" > "$TMP" && mv "$TMP" "$CFG"; then
  :
else
  rm -f "$TMP"
fi
rm -f /usr/data/.next_boot_aa /tmp/.jolion_target_mac /tmp/.jolion_bt_idle \
      /usr/data/property/persist.suding.connect.type \
      /tmp/.aa_wd_live /tmp/.aa_wd_disc /tmp/.aa_wd_ever_disc /tmp/.aa_wd_bt_reconn
setprop persist.sys.link.type 0 >/dev/null 2>&1
printf '0' > /usr/data/property/persist.sys.link.type 2>/dev/null
sync
printf '{"ok":true,"action":"return_menu"}\n'
if command -v setsid >/dev/null 2>&1; then
  setsid sh -c 'sleep 1; /sbin/reboot' </dev/null >/dev/null 2>&1 &
else
  (sleep 1; /sbin/reboot) </dev/null >/dev/null 2>&1 &
fi
