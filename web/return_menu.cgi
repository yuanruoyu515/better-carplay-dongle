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
rm -f /usr/data/.next_boot_aa /tmp/.mazda_target_mac /tmp/.mazda_bt_idle \
      /usr/data/property/persist.suding.connect.type \
      /tmp/.aa_wd_live /tmp/.aa_wd_disc /tmp/.aa_wd_ever_disc /tmp/.aa_wd_bt_reconn
setprop persist.sys.link.type 0 >/dev/null 2>&1
sync
printf '{"ok":true,"action":"return_menu"}\n'
if command -v setsid >/dev/null 2>&1; then
  setsid sh -c 'sleep 1; /sbin/reboot' </dev/null >/dev/null 2>&1 &
else
  (sleep 1; /sbin/reboot) </dev/null >/dev/null 2>&1 &
fi
