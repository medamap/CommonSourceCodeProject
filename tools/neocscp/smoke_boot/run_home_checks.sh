#!/bin/bash
# TEM-0155 end-to-end checks: unit rules + wizard launches.
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT="$PWD"
STAGE="MewMew/Staging/TEM-0155"
WORK="$ROOT/$STAGE/scratch/e2e"
FAIL=0
note() { echo "$1"; }
bad() { echo "FAIL: $1"; FAIL=1; }

# --- unit checks ---
c++ -std=c++20 -O1 -INeoCSCP/include -INeoCSCP \
  tools/neocscp/smoke_boot/test_home.cpp NeoCSCP/platform/mac/mac_home.cpp \
  -o "$ROOT/$STAGE/scratch/test_home" || { echo "RESULT: FAIL (unit build)"; exit 1; }
"$ROOT/$STAGE/scratch/test_home" || FAIL=1

# --- assemble a launcher-driven app tree ---
rm -rf "$WORK"
mkdir -p "$WORK/apptree/config" "$WORK/apptree/home" "$WORK/apptree/logs" "$WORK/fakehome"
cp -R "$ROOT/$STAGE/scratch/build/x1turbo.app" "$WORK/apptree/"
mv "$WORK/apptree/x1turbo.app/Contents/MacOS/x1turbo" \
   "$WORK/apptree/x1turbo.app/Contents/MacOS/x1turbo-real"
clang -O2 -o "$WORK/apptree/x1turbo.app/Contents/MacOS/x1turbo" datastore/neocscp_launcher.c \
  || { echo "RESULT: FAIL (launcher build)"; exit 1; }
cp NeoCSCP/config/x1turbo.ini "$WORK/apptree/config/"
ln -s "$ROOT/persistent" "$WORK/persistent"
LAUNCHER="$WORK/apptree/x1turbo.app/Contents/MacOS/x1turbo"
INI="$WORK/apptree/x1turbo.ini"
LOG="$WORK/apptree/logs/last-launch.log"

launch() {  # $1 = choice; echoes pid
  # TEM-0173: these checks are about the wizard, not the assets
  # prompt; a freshly created home has no ROM files yet, so the
  # missing-assets check is scripted off here.
  NEO_CSCP_HOME_ROOT="$WORK/fakehome" NEO_CSCP_HOME_CHOICE="$1" \
  NEOCSCP_ASSETS_CHOICE="skip" \
    "$LAUNCHER" >/dev/null 2>&1 &
  echo $!
}
alive() { kill -0 "$1" 2>/dev/null; }
stop_app() { kill "$1" 2>/dev/null; sleep 1; kill -9 "$1" 2>/dev/null; }

# (a) first run, Documents choice
PID=$(launch documents); sleep 7
if alive "$PID"; then note "a: app running after wizard"; else bad "a: app exited early"; fi
stop_app "$PID"
grep -q "folder = $WORK/fakehome/Documents/NeoCSCP/x1turboROM" "$INI" \
  && note "a: ini records the Documents home" || bad "a: ini content wrong"
for d in CommonSourceCodeProject DISK CART TAPE CD; do
  [ -d "$WORK/fakehome/Documents/NeoCSCP/x1turboROM/$d" ] || bad "a: missing $d"
done
grep -q "render_backend" "$LOG" && note "a: startup proceeded" || bad "a: startup did not proceed"

# (b) second run: ini resolves, wizard must not run (choice=cancel would exit)
PID=$(launch cancel); sleep 7
if alive "$PID"; then note "b: ini resolution, no wizard"; else bad "b: wizard ran despite ini"; fi
stop_app "$PID"

# (c) recorded home deleted: first run again, Application Support choice
rm -rf "$WORK/fakehome/Documents/NeoCSCP/x1turboROM"
PID=$(launch appsupport); sleep 7
if alive "$PID"; then note "c: app running after re-wizard"; else bad "c: app exited early"; fi
stop_app "$PID"
grep -q "folder = $WORK/fakehome/Library/Application Support/NeoCSCP/x1turboROM" "$INI" \
  && note "c: ini records the Application Support home" || bad "c: ini content wrong"
[ -d "$WORK/fakehome/Library/Application Support/NeoCSCP/x1turboROM/DISK" ] \
  || bad "c: appsupport tree missing"

# (d) ini deleted + cancel: the app must quit on its own
rm -f "$INI"
PID=$(launch cancel)
for i in 1 2 3 4 5 6 7 8 9 10; do alive "$PID" || break; sleep 1; done
if alive "$PID"; then bad "d: app kept running after cancel"; stop_app "$PID";
else note "d: cancel quits the app"; fi

if [ "$FAIL" -eq 0 ]; then echo "E2E RESULT: PASS"; else echo "E2E RESULT: FAIL"; exit 1; fi
