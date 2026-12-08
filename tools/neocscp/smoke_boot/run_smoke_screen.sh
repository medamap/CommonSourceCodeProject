#!/bin/bash
# Builds and runs the X1turbo screen confirmation smoke scenario (TEM-0107).
#
#   run_smoke_screen.sh [evidence_dir]
#
# Builds the application objects with the standard bundle builder,
# compiles tools/neocscp/smoke_boot/smoke_screen.mm against them, runs
# the scenario against the real ROM home, and leaves the evidence
# (spool transcript, screenshot PNGs, smoke-screen-result.json) in
# evidence_dir. Exit code is the scenario's: 0 = boot confirmed.
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT="$PWD"
EVIDENCE="${1:-$ROOT/tools/neocscp/smoke_boot/evidence}"
BUILD_DIR="${SMOKE_BUILD_DIR:-$ROOT/tools/neocscp/smoke_boot/.build}"
# The core VM resolves its ROM files in the home itself (TEM-0246): the ROM
# files are read from <rom_home>/<file>, on the same level as the media
# folders.
# The default is the checkout home the application itself runs with.
export NEO_CSCP_X1_ROM_HOME="${NEO_CSCP_X1_ROM_HOME:-$ROOT/NeoCSCP/home}"

mkdir -p "$EVIDENCE" "$BUILD_DIR/obj"

if [ ! -f "$BUILD_DIR/obj/mac_shell.o" ]; then
  python3 tools/neocscp/mac_app_bundle.py build-x1turbo \
    --out-dir "$BUILD_DIR" --obj-dir "$BUILD_DIR/obj" > "$BUILD_DIR/build.log" 2>&1 || {
    echo "app build failed; see $BUILD_DIR/build.log"
    exit 2
  }
fi

clang++ -std=c++17 -Wall -Wextra -Werror -fobjc-arc -fobjc-exceptions \
  -INeoCSCP/include -INeoCSCP -INeoCSCP/render -INeoCSCP/platform/mac \
  -c tools/neocscp/smoke_boot/smoke_screen.mm -o "$BUILD_DIR/smoke_screen.o" || exit 2

# mac_main_entry.o carries the application entry point; the scenario
# has its own main, so it links the no-entry twin mac_main.o instead.
OBJS=()
for o in "$BUILD_DIR/obj"/*.o; do
  if [ "$(basename "$o")" != "mac_main_entry.o" ]; then
    OBJS+=("$o")
  fi
done
clang++ "$BUILD_DIR/smoke_screen.o" "${OBJS[@]}" \
  -framework Foundation -framework Metal -framework Cocoa -framework QuartzCore \
  -framework CoreVideo -framework CoreText -framework CoreGraphics \
  -framework AudioToolbox \
  -o "$BUILD_DIR/smoke_screen" || exit 2

"$BUILD_DIR/smoke_screen" "$EVIDENCE" "$ROOT/tools/neocscp/smoke_boot/reference/x1turbo_ipl_scale025.png"
