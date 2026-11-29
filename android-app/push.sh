#!/bin/sh
# push.sh FILE.js: evaluate FILE.js in the running app (the script socket, app.c). The app listens on the device's
# loopback only, so adb forwards the port. Prints ok or the error text.
#   push.sh my.js          adb forward tcp:8765 tcp:8765, then nc -N localhost 8765 < my.js
#   push.sh -d my.js       also install it as files/main.js, so the next start runs it
set -e
copy=0; [ "$1" = -d ] && { copy=1; shift; }
[ -f "${1:-}" ] || { echo "usage: $0 [-d] FILE.js" >&2; exit 2; }
adb forward tcp:8765 tcp:8765 >/dev/null
nc -N localhost 8765 <"$1"
if [ "$copy" = 1 ]; then
  adb shell run-as org.rsenn.qjsapp sh -c 'cat > files/main.js' <"$1" && echo "installed files/main.js"
fi
