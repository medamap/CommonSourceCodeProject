#!/bin/bash
# Builds and runs the TEM-0156 checks: the unit checks of the Draw
# Method menu group (test_i18n) and the live scenario (smoke_i18n:
# runtime backend switching, the Auto dynamic label, greyed-out GLES
# rows, the mailbox, persistence).
#
#   run_i18n_checks.sh [evidence_dir]
#
# Exit code 0 = all checks pass.
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT="$PWD"
EVIDENCE="${1:-$ROOT/tools/neocscp/smoke_boot/evidence_i18n}"
BUILD_DIR="${SMOKE_BUILD_DIR:-$ROOT/tools/neocscp/smoke_boot/.build}"
export NEO_CSCP_X1_ROM_HOME="${NEO_CSCP_X1_ROM_HOME:-$ROOT/NeoCSCP/home}"

mkdir -p "$EVIDENCE" "$BUILD_DIR/obj"

# The app is rebuilt when the objects are missing or older than the sources
# of the port: the objects of the build directory are a cache, and the
# checks have to run against the sources of the tree (TEM-0249).
NEEDS_BUILD=1
if [ -f "$BUILD_DIR/obj/mac_shell.o" ]; then
  NEWER=$(find NeoCSCP/platform/mac \( -name '*.cpp' -o -name '*.mm' -o -name '*.hpp' \) \
    -newer "$BUILD_DIR/obj/mac_shell.o" | head -1)
  if [ -z "$NEWER" ]; then
    NEEDS_BUILD=0
  fi
fi
if [ "$NEEDS_BUILD" -eq 1 ]; then
  python3 -m tools.neocscp.mac_app_bundle build-x1turbo \
    --out-dir "$BUILD_DIR" --obj-dir "$BUILD_DIR/obj" > "$BUILD_DIR/build.log" 2>&1 || {
    echo "app build failed; see $BUILD_DIR/build.log"
    exit 2
  }
fi

INCLUDES="-INeoCSCP/include -INeoCSCP -INeoCSCP/render -INeoCSCP/platform/mac"
CXXFLAGS="-std=c++17 -Wall -Wextra -Werror -fobjc-arc -fobjc-exceptions"

OBJS=()
for o in "$BUILD_DIR/obj"/*.o; do
  # The entry of the app carries its own main(): it is left out of the
  # link of the checks (the name of the object is the one of the build
  # pipeline now, and the old one for the caches of the older runs).
  case "$(basename "$o")" in
    mac_main_entry.o|neo_entry_mac_main.o) ;;
    *) OBJS+=("$o") ;;
  esac
done
FRAMEWORKS="-framework Foundation -framework Metal -framework Cocoa -framework QuartzCore -framework CoreVideo -framework CoreText -framework CoreGraphics -framework AudioToolbox"

# --- Unit checks ---------------------------------------------------------
clang++ $CXXFLAGS -Qunused-arguments $INCLUDES \
  -c tools/neocscp/smoke_boot/test_i18n.cpp -o "$BUILD_DIR/test_i18n.o" || exit 2
clang++ "$BUILD_DIR/test_i18n.o" "${OBJS[@]}" $FRAMEWORKS \
  -o "$BUILD_DIR/test_i18n" || exit 2
"$BUILD_DIR/test_i18n" || exit 1

# --- Live scenario --------------------------------------------------------
clang++ $CXXFLAGS $INCLUDES \
  -c tools/neocscp/smoke_boot/smoke_i18n.mm -o "$BUILD_DIR/smoke_i18n.o" || exit 2
clang++ "$BUILD_DIR/smoke_i18n.o" "${OBJS[@]}" $FRAMEWORKS \
  -o "$BUILD_DIR/smoke_i18n" || exit 2

"$BUILD_DIR/smoke_i18n" "$EVIDENCE"
