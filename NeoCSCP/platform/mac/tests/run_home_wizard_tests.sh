#!/bin/sh
# The policy test of the home folder wizard of the app's own GUI (TEM-0241).
# The wizard is a portable state machine: no window and no AppKit are needed.
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
# The scratch of the test lives in the staging directory of the ticket (no
# /tmp): OUT_DIR may name another directory.
OUT_DIR=${OUT_DIR:-$ROOT/MewMew/Staging/TEM-0241/scratch/wizard-tests}
mkdir -p "$OUT_DIR"
CXX=${CXX:-c++}
"$CXX" -std=c++17 -Wall -Wextra -Werror -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_home_wizard_test.cpp -o "$OUT_DIR/home-wizard-test"
"$OUT_DIR/home-wizard-test"
