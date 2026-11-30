#!/bin/bash
# Builds and runs the TEM-0161 checks: the unit checks of the platform
# menu and the display filter configuration (test_filter) and the live
# scenario (smoke_filter: negotiation, presented-pixel evidence, the
# mailbox, persistence, the Direct grey-out).
#
#   run_filter_checks.sh [evidence_dir]
#
# Exit code 0 = all checks pass.
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT="$PWD"
EVIDENCE="${1:-$ROOT/tools/neocscp/smoke_boot/evidence_filter}"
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

# mac_main_entry.o carries the application entry point; the checks have
# their own main, so it links the no-entry twin instead.
OBJS=()
for o in "$BUILD_DIR/obj"/*.o; do
  if [ "$(basename "$o")" != "mac_main_entry.o" ]; then
    OBJS+=("$o")
  fi
done
FRAMEWORKS="-framework Foundation -framework Metal -framework Cocoa -framework QuartzCore -framework CoreVideo -framework CoreText -framework CoreGraphics -framework AudioToolbox"

# --- Unit checks ---------------------------------------------------------
clang++ $CXXFLAGS -Qunused-arguments $INCLUDES \
  -c tools/neocscp/smoke_boot/test_filter.cpp -o "$BUILD_DIR/test_filter.o" || exit 2
clang++ "$BUILD_DIR/test_filter.o" "${OBJS[@]}" $FRAMEWORKS \
  -o "$BUILD_DIR/test_filter" || exit 2
"$BUILD_DIR/test_filter" || exit 1

# --- Live scenario --------------------------------------------------------
clang++ $CXXFLAGS $INCLUDES \
  -c tools/neocscp/smoke_boot/smoke_filter.mm -o "$BUILD_DIR/smoke_filter.o" || exit 2
clang++ "$BUILD_DIR/smoke_filter.o" "${OBJS[@]}" $FRAMEWORKS \
  -o "$BUILD_DIR/smoke_filter" || exit 2

"$BUILD_DIR/smoke_filter" "$EVIDENCE"
