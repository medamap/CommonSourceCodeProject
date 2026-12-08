#!/bin/bash
# TEM-0155 end-to-end checks: unit rules + wizard launches.
#
# TEM-0242: the checks follow the new rules of the launcher and of the ini:
#   * there is no config/ folder any more: the ONE ini of the machine sits
#     next to the bundle, and a bundle that carries its own ini needs nothing
#     from the checkout;
#   * the log of the launcher goes to the application support area of the app
#     (the checks redirect it into their own work directory with
#     NEO_CSCP_LAUNCH_LOG, so the check stays hermetic);
#   * the work directory of the check is fresh for every run (nothing is
#     deleted).
#
# The bundle under test is the newest x1turbo.app of a BuildBatch run
# (NEO_CSCP_TEST_APP overrides it).
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT="$PWD"
STAGE="MewMew/Staging/TEM-0155"
WORK_ROOT="${NEO_CSCP_HOME_CHECKS_WORK:-$ROOT/$STAGE/scratch}"
STAMP="$(date +%Y%m%d-%H%M%S)-$$"
WORK="$WORK_ROOT/e2e-$STAMP"
FAIL=0
note() { echo "$1"; }
bad() { echo "FAIL: $1"; FAIL=1; }
mkdir -p "$WORK_ROOT" "$WORK"

# --- the bundle under test ---
BUNDLE="${NEO_CSCP_TEST_APP:-}"
if [ -z "$BUNDLE" ]; then
    BUNDLE="$(ls -dt "$ROOT"/NeoCSCP/BuildBatch/mac_*/x1turbo.app 2>/dev/null | head -1)"
fi
if [ -z "$BUNDLE" ] || [ ! -d "$BUNDLE" ]; then
    BUNDLE="$ROOT/$STAGE/scratch/build/x1turbo.app"
fi
note "bundle under test: $BUNDLE"

# --- unit checks ---
c++ -std=c++20 -O1 -INeoCSCP/include -INeoCSCP \
  tools/neocscp/smoke_boot/test_home.cpp NeoCSCP/platform/mac/mac_home.cpp \
  -o "$WORK_ROOT/test_home" || { echo "RESULT: FAIL (unit build)"; exit 1; }
"$WORK_ROOT/test_home" || FAIL=1

# --- assemble a launcher-driven app tree ---
mkdir -p "$WORK/apptree/home" "$WORK/apptree/logs" "$WORK/fakehome"
# The built bundle already contains both the launcher and x1turbo-real.
cp -R "$BUNDLE" "$WORK/apptree/"
# TEM-0242: the config/ folder is abolished.  A bundle that carries its own
# ini (the bundles of the new layout do) needs nothing from the checkout:
# the launcher puts the copy of its ini next to the bundle.  A bundle of the
# old layout gets the ini of the checkout next to the bundle.
if [ ! -f "$WORK/apptree/x1turbo.app/Contents/Resources/x1turbo.ini" ]; then
    cp NeoCSCP/config/x1turbo.ini "$WORK/apptree/x1turbo.ini"
fi
LAUNCHER="$WORK/apptree/x1turbo.app/Contents/MacOS/x1turbo"
INI="$WORK/apptree/x1turbo.ini"
LOG="$WORK/apptree/logs/last-launch.log"

launch() {  # $1 = choice; echoes pid
  # TEM-0173: these checks are about the wizard, not the assets
  # prompt; a freshly created home has no ROM files yet, so the
  # missing-assets check is scripted off here.
  NEO_CSCP_HOME_ROOT="$WORK/fakehome" NEO_CSCP_HOME_CHOICE="$1" \
  NEOCSCP_ASSETS_CHOICE="skip" NEO_CSCP_LAUNCH_LOG="$LOG" \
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
for d in DISK CART TAPE CD; do
  [ -d "$WORK/fakehome/Documents/NeoCSCP/x1turboROM/$d" ] || bad "a: missing $d"
done
[ -d "$WORK/fakehome/Documents/NeoCSCP/x1turboROM/CommonSourceCodeProject" ] \
  && bad "a: the CommonSourceCodeProject folder must not be created" \
  || note "a: no CommonSourceCodeProject folder is created"
grep -q "render_backend" "$LOG" && note "a: startup proceeded" || bad "a: startup did not proceed"
# TEM-0242: the settings of the machine stay in the ini when the home record
# is written (the ini of the machine is ONE file).
grep -q "\[mac\]" "$INI" && note "a: the ini keeps the settings of the machine" \
  || bad "a: the ini lost the settings of the machine"

# (b) second run: ini resolves, wizard must not run (choice=cancel would exit)
PID=$(launch cancel); sleep 7
if alive "$PID"; then note "b: ini resolution, no wizard"; else bad "b: wizard ran despite ini"; fi
stop_app "$PID"

# (c) recorded home deleted: first run again, Application Support choice
# (the folder is moved aside, never deleted: nothing of this check removes
# a file)
mv "$WORK/fakehome/Documents/NeoCSCP/x1turboROM" \
   "$WORK/fakehome/Documents/NeoCSCP/x1turboROM.gone" 2>/dev/null
PID=$(launch appsupport); sleep 7
if alive "$PID"; then note "c: app running after re-wizard"; else bad "c: app exited early"; fi
stop_app "$PID"
grep -q "folder = $WORK/fakehome/Library/Application Support/NeoCSCP/x1turboROM" "$INI" \
  && note "c: ini records the Application Support home" || bad "c: ini content wrong"
[ -d "$WORK/fakehome/Library/Application Support/NeoCSCP/x1turboROM/DISK" ] \
  && note "c: appsupport tree present" || bad "c: appsupport tree missing"

# (d) ini deleted + cancel: the app must quit on its own
# (the ini is moved aside, never deleted)
mv "$INI" "$WORK/x1turbo.ini.gone" 2>/dev/null
PID=$(launch cancel)
for i in 1 2 3 4 5 6 7 8 9 10; do alive "$PID" || break; sleep 1; done
if alive "$PID"; then bad "d: app kept running after cancel"; stop_app "$PID";
else note "d: cancel quits the app"; fi

note "work directory: $WORK"
if [ "$FAIL" -eq 0 ]; then echo "E2E RESULT: PASS"; else echo "E2E RESULT: FAIL"; exit 1; fi
