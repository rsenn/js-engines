#!/bin/sh
# config2cmake.sh [CONFIG] - turn a kconfig .config into the plan `make stack` executes, one line per step.
#   driver configure=cfg-musl jobs=8                 DRIVER_* symbols: inputs for the driver
#   global -DBUILD_QUICKJS=AUTO ...                  goes to every cmake call
#   engine-v8 OUT=/x                                 build-v8.sh with these environment variables
#   wrap-v8 V8OUT=/x check                           make -f qjs-api-wrap/v8.mk with these arguments
#   install-spidermonkey NAME=x STRIP=1              tools/kconfig/install-engine.sh with these arguments (prefix: `driver install_prefix=`)
#   qjs-<p> -DWITH_SSL=ON ...                        only to that project's cmake call
#   source qjs-<p> DIR                               PROJ_<p>__SOURCE_DIR: the existing source directory of that project
# The steps come in the order of the menu: engines, wrappers, installs of the engines, projects.
# Naming (see README.md): a plain bool is -DNAME=ON, a string keeps its value, NAME__VALUE in a
# choice is -DNAME=VALUE, PROJ_<p> switches a project on, PROJ_<p>__<VAR> is -D<VAR> for it,
# ENG_<e>__<VAR> is the environment variable VAR of build-<e>.sh (bool: VAR=1), WRAP_<e>__<VAR> a
# make variable of the wrapper (CHECK: the `check` target), MENU_* is menu-internal and left out,
# DRIVER_* goes to the driver line. A wrapper also gets its engine's directory: BUILD -> JSC,
# OUT -> V8OUT, OBJ -> SMOBJ (the variables the wrapper makefiles use).
awk -F= '
function step(k) { if (!(k in seen)) { seen[k] = 1; order[++n] = k } }
function arg(k, s) { a[k] = a[k] " " s }
/^# PROJ_[a-z0-9]+__(MODULE_[A-Z0-9_]+|USE_EXIV2|ENABLE_TCC) is not set$/ { nm = $0; sub(/^# PROJ_/, "", nm); sub(/ is not set$/, "", nm); split(nm, q, "__"); arg("qjs-" q[1], "-D" q[2] "=OFF"); next }  # an unset MODULE_ bool (and USE_EXIV2, ENABLE_TCC) is OFF (the cmake default is ON)
/^# PROJ_modules__QJSM_SOUND is not set$/ { arg("qjs-modules", "-DEXTERNAL_MODULES="); next }  # drops a cached list
/^#/ || /^$/ { next }
{ k = $1; v = $2; sub(/^"/, "", v); sub(/"$/, "", v) }
k ~ /^MENU_/ { next }
k ~ /^DRIVER_/ { if (v != "") drv = drv " " tolower(substr(k, 8)) "=" v; next }
k ~ /^ENG_[a-z0-9]+$/ { if (v == "y") step("engine-" substr(k, 5)); next }
k ~ /^ENG_/ {
  split(substr(k, 5), p, "__"); e = p[1]; var = p[2]; val[e, var] = (v == "y" ? "1" : v)
  if (v == "y") arg("engine-" e, var "=1"); else if (v != "") arg("engine-" e, var "=" v)
  next }
k ~ /^WRAP_[a-z0-9]+$/ { if (v == "y") step("wrap-" substr(k, 6)); next }
k ~ /^WRAP_/ {
  split(substr(k, 6), p, "__"); e = p[1]; var = p[2]
  if (var == "CHECK") { if (v == "y") arg("wrap-" e, "check") }
  else if (v == "y") arg("wrap-" e, var "=1"); else if (v != "") arg("wrap-" e, var "=" v)
  next }
k ~ /^INST_[a-z0-9]+$/ { if (v == "y") step("install-" substr(k, 6)); next }
k ~ /^INST_/ {
  split(substr(k, 6), p, "__"); e = p[1]; var = p[2]
  if (v == "y") arg("install-" e, var "=1"); else if (v != "") arg("install-" e, var "=" v)
  next }
k ~ /^PROJ_[a-z0-9]+$/ { if (v == "y") step("qjs-" substr(k, 6)); next }
k ~ /^PROJ_/ {
  n3 = split(substr(k, 6), p, "__"); e = p[1]; var = p[2]
  if (var == "SOURCE_DIR") { if (v != "") srcdir["qjs-" e] = v; next }
  if (var == "QJSM_SOUND") { if (v == "y") qjsm_sound = 1; next }  # not a cmake option, see END
  if (n3 == 3) { if (v == "y" && p[3] != "AUTO") arg("qjs-" e, "-D" var "=" p[3]); next }  # choice member: AUTO is the default
  if (v == "y") arg("qjs-" e, "-D" var "=ON"); else if (v != "") arg("qjs-" e, "-D" var "=" v)
  next }
k ~ /__/ { split(k, p, "__"); if (v == "y") glob = glob " -D" p[1] "=" p[2]; next }
v == "y" { glob = glob " -D" k "=ON"; next }
v != "" { glob = glob " -D" k "=" v }
END {
  mapv["jsc"] = "BUILD JSC"; mapv["v8"] = "OUT V8OUT"; mapv["spidermonkey"] = "OBJ SMOBJ"; mapv["txiki"] = "BUILD TXBUILD SRC TXIKI"
  if (drv != "") print "driver" drv
  print "global" glob
  # qjsm links the static modules of qjs-sound: build that first; stack.sh puts its build directory for @qjs-sound@
  if (qjsm_sound && ("qjs-sound" in seen)) {
    mods = ""
    c = split("labsound stk sndobj", m, " ")
    for (j = 1; j <= c; j++)
      if (index(a["qjs-sound"] " ", "-DMODULE_" toupper(m[j]) "=ON ")) mods = mods (mods == "" ? "" : ";") "@qjs-sound@/quickjs-" m[j] ".module.cmake"
    if (mods != "") {
      arg("qjs-modules", "-DEXTERNAL_MODULES=" mods)
      j = 0
      for (i = 1; i <= n; i++) if (order[i] != "qjs-sound") {
        if (order[i] == "qjs-modules") sorted[++j] = "qjs-sound"
        sorted[++j] = order[i]
      }
      for (i = 1; i <= j; i++) order[i] = sorted[i]
    }
  }
  for (i = 1; i <= n; i++) {
    k = order[i]; line = a[k]
    if (k ~ /^wrap-/) { e = substr(k, 6); if (e in mapv) { c = split(mapv[e], m, " "); for (j = 1; j < c; j += 2) if (val[e, m[j]] != "") line = " " m[j + 1] "=" val[e, m[j]] line } }
    print k line
    if (k in srcdir) print "source " k " " srcdir[k]
  }
}' "${1:-.config}"
