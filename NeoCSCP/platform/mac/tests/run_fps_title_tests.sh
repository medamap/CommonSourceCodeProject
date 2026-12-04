#!/bin/sh
# The unit tests of the window title and of the measured frame rate
# (TEM-0192).
#
# The work directory stays inside the checkout (no /tmp), and nothing is
# removed: the artifacts of the run are kept for the evidence.
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
WORK=${TEM0192_WORK:-$ROOT/MewMew/Staging/TEM-0192/scratch/fps-title-tests}
mkdir -p "$WORK"
CXX=${CXX:-c++}
FLAGS='-std=c++17 -Wall -Wextra -Werror'
"$CXX" $FLAGS -I NeoCSCP/include -I NeoCSCP/platform/mac \
  NeoCSCP/platform/mac/mac_config.cpp \
  NeoCSCP/platform/mac/tests/mac_fps_title_test.cpp -o "$WORK/mac_fps_title_test"
"$WORK/mac_fps_title_test" "$WORK"
