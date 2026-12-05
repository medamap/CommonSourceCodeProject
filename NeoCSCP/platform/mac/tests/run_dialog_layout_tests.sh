#!/bin/sh
# The layout checks of the dialogs of the app's own GUI (TEM-0253).
# The dialogs are portable state machines: no window and no AppKit are
# needed.  The scratch of the test lives in the staging directory of the
# ticket (no /tmp): OUT_DIR may name another directory.
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
OUT_DIR=${OUT_DIR:-$ROOT/MewMew/Staging/TEM-0253/scratch/dialog-layout-tests}
mkdir -p "$OUT_DIR"
CXX=${CXX:-c++}
"$CXX" -std=c++17 -Wall -Wextra -Werror -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_dialog_layout_test.cpp -o "$OUT_DIR/dialog-layout-test"
"$OUT_DIR/dialog-layout-test"
