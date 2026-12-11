#!/bin/bash
# Standalone fixture; no app launch or window creation.
set -euo pipefail
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
OBJ=${1:?production object directory required}
OUT=${2:?output directory required}
mkdir -p "$OUT"
OBJS=()
for o in "$OBJ"/*.o; do
  case "$(basename "$o")" in neo_entry_mac_main.o|mac_main_entry.o) ;; *) OBJS+=("$o");; esac
done
clang++ -std=c++17 -Wall -Wextra -Werror -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_screen_margin_menu_fixture.cpp "${OBJS[@]}" \
  -framework Foundation -framework Metal -framework Cocoa -framework QuartzCore \
  -framework CoreVideo -framework CoreText -framework CoreGraphics -framework AudioToolbox \
  -o "$OUT/menu-fixture"
"$OUT/menu-fixture"
