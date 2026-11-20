#!/bin/sh
# config2cmake.sh [CONFIG] - turn a kconfig .config into cmake -D arguments, one line per project.
#   global -DENGINE=QUICKJS -DTARGET=MUSL ...        goes to every cmake call
#   qjs-<p> -DWITH_SSL=ON ...                        only to that project's call
#   driver configure=cfg-musl                        DRIVER_* symbols: inputs for whatever runs the configure
# Naming (see README.md): a plain bool is -DNAME=ON, a string keeps its value, NAME__VALUE in a
# choice is -DNAME=VALUE, PROJ_<p> switches a project on, PROJ_<p>__<VAR> is -D<VAR> for it,
# MENU_* is menu-internal and left out, DRIVER_* goes to the driver line.
awk -F= '
function proj(n) { if (!(n in seen)) { seen[n] = 1; order[++np] = n } }
/^#/ || /^$/ { next }
{ k = $1; v = $2; sub(/^"/, "", v); sub(/"$/, "", v) }
k ~ /^MENU_/ { next }
k ~ /^DRIVER_/ { if (v != "") { n = tolower(substr(k, 8)); drv = drv " " n "=" v }; next }
k ~ /^PROJ_[a-z0-9]+$/ { if (v == "y") proj(substr(k, 6)); next }
k ~ /^PROJ_/ {
  split(substr(k, 6), a, "__"); n = a[1]; var = a[2]
  if (v == "y") pa[n] = pa[n] " -D" var "=ON"
  else if (v != "") pa[n] = pa[n] " -D" var "=" v
  next }
k ~ /__/ { split(k, a, "__"); if (v == "y") glob = glob " -D" a[1] "=" a[2]; next }
v == "y" { glob = glob " -D" k "=ON"; next }
v != "" { glob = glob " -D" k "=" v }
END { if (drv != "") print "driver" drv; print "global" glob; for (i = 1; i <= np; i++) print "qjs-" order[i] pa[order[i]] }
' "${1:-.config}"
