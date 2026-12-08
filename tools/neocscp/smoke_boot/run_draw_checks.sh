#!/bin/bash
# Builds and runs the TEM-0158 checks: the unit checks of the Draw
# Method menu group (test_draw) and the live scenario (smoke_draw:
# runtime backend switching, the Auto dynamic label, greyed-out GLES
# rows, the mailbox, persistence).
#
#   run_draw_checks.sh [evidence_dir]
#
# Exit code 0 = all checks pass.
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT="$PWD"
EVIDENCE="${1:-$ROOT/tools/neocscp/smoke_boot/evidence_draw}"
BUILD_DIR="${SMOKE_BUILD_DIR:-$ROOT/tools/neocscp/smoke_boot/.build}"
export NEO_CSCP_X1_ROM_HOME="${NEO_CSCP_X1_ROM_HOME:-$ROOT/NeoCSCP/home}"

mkdir -p "$EVIDENCE" "$BUILD_DIR/obj"

if [ ! -f "$BUILD_DIR/obj/mac_shell.o" ]; then
  python3 tools/neocscp/mac_app_bundle.py build-x1turbo \
    --out-dir "$BUILD_DIR" --obj-dir "$BUILD_DIR/obj" > "$BUILD_DIR/build.log" 2>&1 || {
    echo "app build failed; see $BUILD_DIR/build.log"
    exit 2
  }
fi

INCLUDES="-INeoCSCP/include -INeoCSCP -INeoCSCP/render -INeoCSCP/platform/mac"
CXXFLAGS="-std=c++17 -Wall -Wextra -Werror -fobjc-arc -fobjc-exceptions"

OBJS=()
for o in "$BUILD_DIR/obj"/*.o; do
  if [ "$(basename "$o")" != "mac_main_entry.o" ]; then
    OBJS+=("$o")
  fi
done
FRAMEWORKS="-framework Foundation -framework Metal -framework Cocoa -framework QuartzCore -framework CoreVideo -framework CoreText -framework CoreGraphics -framework AudioToolbox"

# --- Unit checks ---------------------------------------------------------
clang++ $CXXFLAGS -Qunused-arguments $INCLUDES \
  -c tools/neocscp/smoke_boot/test_draw.cpp -o "$BUILD_DIR/test_draw.o" || exit 2
clang++ "$BUILD_DIR/test_draw.o" "${OBJS[@]}" $FRAMEWORKS \
  -o "$BUILD_DIR/test_draw" || exit 2
"$BUILD_DIR/test_draw" || exit 1

# --- Live scenario --------------------------------------------------------
clang++ $CXXFLAGS $INCLUDES \
  -c tools/neocscp/smoke_boot/smoke_draw.mm -o "$BUILD_DIR/smoke_draw.o" || exit 2
clang++ "$BUILD_DIR/smoke_draw.o" "${OBJS[@]}" $FRAMEWORKS \
  -o "$BUILD_DIR/smoke_draw" || exit 2

"$BUILD_DIR/smoke_draw" "$EVIDENCE"
