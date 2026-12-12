#!/bin/bash
# No app/window creation. Link the production objects used by the app.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
OBJ=${1:?production native object directory required}
OUT=${2:?output directory required}
mkdir -p "$OUT"
OBJS=()
for o in "$OBJ"/*.o; do
  case "$(basename "$o")" in neo_entry_mac_main.o|mac_main_entry.o) ;; *) OBJS+=("$o");; esac
done
clang++ -std=c++17 -Wall -Wextra -Werror -INeoCSCP -INeoCSCP/platform/mac -INeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_reserved_overlay_fixture.cpp "${OBJS[@]}" \
  -framework Foundation -framework Metal -framework Cocoa -framework QuartzCore \
  -framework CoreVideo -framework CoreText -framework CoreGraphics -framework AudioToolbox -framework IOKit \
  -o "$OUT/reserved-overlay-fixture"
"$OUT/reserved-overlay-fixture"
