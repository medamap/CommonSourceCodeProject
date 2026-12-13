#!/bin/sh
# Unit and integration tests for TEM-0308 one-board board_view wiring.
# Builds into checkout-local NeoCSCP/platform/mac/tests/.build (never /tmp).
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
python3 NeoCSCP/platform/mac/generate_board_geometry.py --check
BUILD_DIR="$ROOT/NeoCSCP/platform/mac/tests/.build"
mkdir -p "$BUILD_DIR"
CXX=${CXX:-clang++}
"$CXX" -std=c++17 -Wall -Wextra -Werror \
  -I NeoCSCP/include -I NeoCSCP -I NeoCSCP/render -I NeoCSCP/platform/mac \
  NeoCSCP/platform/mac/tests/mac_board_view_test.cpp \
  NeoCSCP/platform/mac/mac_board_view.cpp \
  NeoCSCP/platform/mac/mac_events.cpp \
  NeoCSCP/platform/mac/mac_events_board.cpp \
  NeoCSCP/gui/board_view.cpp \
  -framework CoreFoundation \
  -o "$BUILD_DIR/mac_board_view_test"
"$BUILD_DIR/mac_board_view_test" "$ROOT"
