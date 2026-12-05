#!/bin/sh
# The fit checks of the texts of the dialogs of the app's own GUI
# (TEM-0253, the supplement 5 of the boss).
#
# The check measures the texts with the font atlas of the menu, so it
# needs CoreText: the test is an Objective-C++ program.
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
OUT_DIR=${OUT_DIR:-$ROOT/MewMew/Staging/TEM-0253/scratch/dialog-text-fit-tests}
mkdir -p "$OUT_DIR"
CXX=${CXX:-clang++}
"$CXX" -std=c++17 -Wall -Wextra -Werror -fobjc-arc -fobjc-exceptions \
  -Qunused-arguments -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_dialog_text_fit_test.cpp \
  NeoCSCP/platform/mac/mac_menu_font.mm NeoCSCP/platform/mac/mac_strings.cpp \
  -framework Foundation -framework CoreText -framework CoreGraphics \
  -o "$OUT_DIR/dialog-text-fit-test"
# The texts of the dialogs name the machine: the check runs with the
# names of two machines (the longest one has to fit as well).
"$OUT_DIR/dialog-text-fit-test" \
  persistent/font/dotgothic16/DotGothic16-Regular.ttf x1turbo
"$OUT_DIR/dialog-text-fit-test" \
  persistent/font/dotgothic16/DotGothic16-Regular.ttf pc8801ma
