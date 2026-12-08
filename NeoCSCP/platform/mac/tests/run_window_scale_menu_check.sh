#!/bin/bash
# TEM-0193: the check of the menu item of the window scale.
#
#   run_window_scale_menu_check.sh <app_bundle> <work_dir> [output_dir]
#
# The script launches the application from its bundle (the application menu
# of the host is only built when the application runs from a bundle), opens
# the menu "Window Scale" of the application menu with System Events, clicks
# the item "1x" and measures the window of the process before and after the
# click.  The check needs the permission of accessibility for System Events;
# without it the script reports SKIP.
set -u
cd "$(dirname "$0")/../../../.." || exit 2
ROOT="$PWD"
BUNDLE="$1"
WORK="$2"
OUT="${3:-$WORK}"
mkdir -p "$WORK" "$OUT" || exit 2
INI="$WORK/x1turbo.ini"
LOG="$WORK/menu_app.log"
BOUNDS="$OUT/window_bounds"
APP="$BUNDLE/Contents/MacOS/x1turbo"

if [ ! -x "$APP" ]; then
  echo "RESULT: FAIL (the application is missing: $APP)"
  exit 1
fi
swiftc -O "$ROOT/NeoCSCP/platform/mac/tests/window_bounds.swift" -o "$BOUNDS" || {
  echo "RESULT: FAIL (the window bounds tool could not be built)"; exit 1; }

python3 - "$ROOT/NeoCSCP/config/x1turbo.ini" "$INI" <<'PY'
import re, sys
source, target = sys.argv[1], sys.argv[2]
text = open(source, encoding="utf-8").read()
text = re.sub(r"^window_width = .*$", "window_width = 400", text, flags=re.M)
text = re.sub(r"^window_height = .*$", "window_height = 300", text, flags=re.M)
if "window_scale" in text:
    text = re.sub(r"^window_scale = .*$", "window_scale = 2", text, flags=re.M)
else:
    text = text.replace("[mac]\n", "[mac]\nwindow_scale = 2\n", 1)
open(target, "w", encoding="utf-8").write(text)
PY

: > "$LOG"
NEO_CSCP_X1_ROM_HOME="$ROOT/NeoCSCP/home" NEOCSCP_ASSETS_CHOICE=skip \
  "$APP" --config "$INI" --machine x1turbo >> "$LOG" 2>&1 &
PID=$!
sleep 8

MENU_ITEMS="$(osascript -e 'tell application "System Events" to tell process "x1turbo" to get name of every menu item of menu 1 of menu bar item 2 of menu bar 1' 2>/dev/null)"
if [ -z "$MENU_ITEMS" ]; then
  kill "$PID" 2>/dev/null
  echo "RESULT: SKIP (System Events cannot read the menu of the application)"
  exit 0
fi
echo "the application menu: $MENU_ITEMS"
case "$MENU_ITEMS" in
  *"Window Scale"*) ;;
  *)
    kill "$PID" 2>/dev/null
    echo "RESULT: FAIL (the menu has no item 'Window Scale')"
    exit 1
    ;;
esac

BEFORE="$("$BOUNDS" "$PID" | head -1)"
osascript -e 'tell application "System Events" to tell process "x1turbo" to click menu item "Window Scale" of menu 1 of menu bar item 2 of menu bar 1' >/dev/null 2>&1
sleep 1
osascript -e 'tell application "System Events" to tell process "x1turbo" to click menu item "1x" of menu 1 of menu item "Window Scale" of menu 1 of menu bar item 2 of menu bar 1' >/dev/null 2>&1
sleep 3
AFTER="$("$BOUNDS" "$PID" | head -1)"
kill "$PID" 2>/dev/null
sleep 1
kill -9 "$PID" 2>/dev/null

{
  echo "window scale changed with the menu of the application (TEM-0193)"
  echo "  before the click of the menu item 1x: $BEFORE"
  echo "  after the click of the menu item 1x:  $AFTER"
  echo "  the [mac] section of the ini file of the machine after the click:"
  grep -E "^window_(scale|width|height) = " "$INI" | sed 's/^/    /'
  echo "  the log of the application:"
  grep "window scale" "$LOG" | sed 's/^/    /'
} | tee "$WORK/window_scale_menu_check.txt"

width_of() { echo "$1" | sed -n 's/.*bounds=\([0-9]*\)x\([0-9]*\).*/\1/p'; }
W1="$(width_of "$BEFORE")"
W2="$(width_of "$AFTER")"
if [ -z "$W1" ] || [ -z "$W2" ]; then
  echo "RESULT: FAIL (the window of the application was not measured)"
  exit 1
fi
if [ "$W1" -ne $((W2 * 2)) ]; then
  echo "RESULT: FAIL (the menu did not halve the window: ${W1} -> ${W2})"
  exit 1
fi
if ! grep -q "^window_scale = 1$" "$INI"; then
  echo "RESULT: FAIL (the [mac] section of the ini file of the machine does not hold the new scale)"
  exit 1
fi
echo "RESULT: PASS (the menu halved the window: ${W1} -> ${W2})"
