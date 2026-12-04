#!/bin/bash
# TEM-0193: the measurement of the window scale with the real application.
#
#   run_window_scale_measurement.sh <app_binary> <work_dir> [output_dir]
#
# The script launches the application twice with the same plain window size
# and with the window scale of one and of two, measures the size of the
# window of the process in both runs and writes the numbers into
# <work_dir>/window_scale_measurement.txt.
#
# The measurement needs a window server: the script measures the window of
# the process with the CoreGraphics window list (tests/window_bounds.swift).
set -u
cd "$(dirname "$0")/../../../.." || exit 2
ROOT="$PWD"
BIN="$1"
WORK="$2"
OUT="${3:-$WORK}"
mkdir -p "$WORK" "$OUT" || exit 2
INI="$WORK/x1turbo.ini"
LOG="$WORK/app.log"
BOUNDS="$OUT/window_bounds"

if [ ! -x "$BIN" ]; then
  echo "RESULT: FAIL (the application binary is missing: $BIN)"
  exit 1
fi
swiftc -O "$ROOT/NeoCSCP/platform/mac/tests/window_bounds.swift" -o "$BOUNDS" || {
  echo "RESULT: FAIL (the window bounds tool could not be built)"; exit 1; }

# The ini file of the machine: the same plain window size in both runs, only
# the window scale differs.
make_ini() {  # $1 = the window scale
  python3 - "$ROOT/NeoCSCP/config/x1turbo.ini" "$INI" "$1" <<'PY'
import re, sys
source, target, scale = sys.argv[1], sys.argv[2], sys.argv[3]
text = open(source, encoding="utf-8").read()
text = re.sub(r"^window_width = .*$", "window_width = 400", text, flags=re.M)
text = re.sub(r"^window_height = .*$", "window_height = 300", text, flags=re.M)
if "window_scale" in text:
    text = re.sub(r"^window_scale = .*$", "window_scale = " + scale, text, flags=re.M)
else:
    text = text.replace("[mac]\n", "[mac]\nwindow_scale = " + scale + "\n", 1)
open(target, "w", encoding="utf-8").write(text)
PY
}

run_once() {  # $1 = the window scale; echoes the bounds of the window
  make_ini "$1"
  NEO_CSCP_X1_ROM_HOME="$ROOT/NeoCSCP/home" NEOCSCP_ASSETS_CHOICE=skip \
    "$BIN" --config "$INI" --machine x1turbo >> "$LOG" 2>&1 &
  local pid=$!
  sleep 8
  local line
  line="$("$BOUNDS" "$pid" | head -1)"
  kill "$pid" 2>/dev/null
  sleep 1
  kill -9 "$pid" 2>/dev/null
  echo "$line"
}

ONE="$(run_once 1)"
TWO="$(run_once 2)"

width_of() { echo "$1" | sed -n 's/.*bounds=\([0-9]*\)x\([0-9]*\).*/\1/p'; }
height_of() { echo "$1" | sed -n 's/.*bounds=\([0-9]*\)x\([0-9]*\).*/\2/p'; }
W1="$(width_of "$ONE")"
H1="$(height_of "$ONE")"
W2="$(width_of "$TWO")"
H2="$(height_of "$TWO")"

{
  echo "window scale measurement with the real application (TEM-0193)"
  echo "  scale 1x: $ONE"
  echo "  scale 2x: $TWO"
  echo "  [mac] section of the ini file of the machine after the runs:"
  sed -n '/^\[mac\]/,/^\[/p' "$INI" | sed 's/^/    /'
} | tee "$WORK/window_scale_measurement.txt"

if [ -z "$W1" ] || [ -z "$W2" ]; then
  echo "RESULT: FAIL (the window of the application was not measured)"
  exit 1
fi
# The measured bounds are the frame of the window: the title bar is added
# once, so the height of the frame does not double exactly.  The plain
# height of the window is 300 points (the ini file of the runs), so the
# title bar is the difference between the frame of the 1x run and 300.
TITLE=$((H1 - 300))
CONTENT_H1=300
CONTENT_H2=$((H2 - TITLE))
{
  echo "  the content of the window: ${W1}x${CONTENT_H1} points (scale 1x) and"
  echo "  ${W2}x${CONTENT_H2} points (scale 2x), the title bar is ${TITLE} points"
} | tee -a "$WORK/window_scale_measurement.txt"

if [ "$W2" -ne $((W1 * 2)) ] || [ "$CONTENT_H2" -ne $((CONTENT_H1 * 2)) ]; then
  echo "RESULT: FAIL (the window did not double: ${W1}x${H1} -> ${W2}x${H2})"
  exit 1
fi
if ! grep -q "^window_scale = 2$" "$INI"; then
  echo "RESULT: FAIL (the [mac] section of the ini file of the machine does not hold the scale)"
  exit 1
fi
echo "RESULT: PASS (the window doubled: ${W1}x${H1} -> ${W2}x${H2})"
