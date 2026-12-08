#!/bin/bash
# TEM-0193: the checks of the window scale of the Mac port.
#
#   run_window_scale_tests.sh [output_dir]
#
# The output directory receives the test binary and the measurement of the
# scale.  The default is the build directory of the tests.
set -u
cd "$(dirname "$0")/../../../.." || exit 2
ROOT="$PWD"
OUT="${1:-$ROOT/NeoCSCP/platform/mac/tests/.build}"
mkdir -p "$OUT" || exit 2

c++ -std=c++20 -O1 -Wall -Wextra \
  -INeoCSCP/include -INeoCSCP -INeoCSCP/platform/mac \
  NeoCSCP/platform/mac/tests/mac_window_scale_test.cpp \
  NeoCSCP/platform/mac/mac_config.cpp \
  NeoCSCP/platform/mac/mac_layout.cpp \
  NeoCSCP/platform/mac/mac_menu_config.cpp \
  -o "$OUT/mac_window_scale_test" || { echo "RESULT: FAIL (build)"; exit 1; }

"$OUT/mac_window_scale_test" "$OUT" || { echo "RESULT: FAIL"; exit 1; }
echo "RESULT: PASS"
