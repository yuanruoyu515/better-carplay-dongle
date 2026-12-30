#!/bin/sh
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
DB="/usr/data/mazda_devices.txt"

DEL_MAC=""
case "$QUERY_STRING" in
  *del=*)
    DEL_MAC=$(printf '%s' "$QUERY_STRING" | sed -n 's/.*del=\([0-9A-Fa-f]\{12\}\).*/\1/p' | tr 'a-f' 'A-F')
    ;;
esac

if [ -n "$DEL_MAC" ]; then
  if [ "$REQUEST_METHOD" != "POST" ]; then
    printf "Status: 405 Method Not Allowed\r\nContent-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\n\r\nPOST required\n"
    exit 0
  fi
  case "$HTTP_HOST" in
    192.168.18.9|192.168.18.9:80) ;;
    *)
      printf "Status: 403 Forbidden\r\nContent-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\n\r\nForbidden\n"
      exit 0
      ;;
  esac
  if [ -n "$HTTP_ORIGIN" ] && [ "$HTTP_ORIGIN" != "http://${HTTP_HOST}" ]; then
    printf "Status: 403 Forbidden\r\nContent-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\n\r\nForbidden\n"
    exit 0
  fi
  if [ -f "$DB" ]; then
    TMP="${DB}.web.$$"
    grep -iv "^${DEL_MAC}|" "$DB" > "$TMP" 2>/dev/null
    RC=$?
    if [ "$RC" -eq 0 ] || [ "$RC" -eq 1 ]; then
      mv "$TMP" "$DB"
      sync
    else
      rm -f "$TMP"
    fi
  fi
fi

printf "Content-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\n\r\n"
if [ -f "$DB" ]; then
  cat "$DB"
fi
