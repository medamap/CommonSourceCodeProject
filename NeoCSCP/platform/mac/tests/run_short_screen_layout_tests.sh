#!/bin/bash
# TEM-0284: the layout unit tests of the short screen (the forced portrait
# switch and the icon step-down).
#
#   run_short_screen_layout_tests.sh [output_dir]
#
# The output directory receives the test binary.  The default is the build
# directory of the tests.
set -u
cd "$(dirname "$0")/../../../.." || exit 2
ROOT="$PWD"
OUT="${1:-$ROOT/NeoCSCP/platform/mac/tests/.build}"
mkdir -p "$OUT" || exit 2

c++ -std=c++20 -O1 -Wall -Wextra \
  -INeoCSCP/include -INeoCSCP -INeoCSCP/platform/mac \
  NeoCSCP/platform/mac/tests/mac_short_screen_layout_test.cpp \
  NeoCSCP/platform/mac/mac_layout.cpp \
  -o "$OUT/mac_short_screen_layout_test" || { echo "RESULT: FAIL (build)"; exit 1; }

"$OUT/mac_short_screen_layout_test" || { echo "RESULT: FAIL"; exit 1; }
echo "RESULT: PASS"
