#!/bin/sh
# The tests of TEM-0231 (the recovery of the configuration):
#
#   * the unit test of the recognizer of the tap gestures (the counts, the
#     gaps, the timing of the commit, the band of the counts that do nothing
#     and the overshoot beyond ten),
#   * the file level test of the rotation of the backups of the
#     configuration and of the swap of the undo,
#   * the test of the item of the menu that undoes the configuration (the
#     item comes from the persistent menu dataset),
#   * the check of the generators of the tables of the menu: the tables of
#     the product are the product form of the persistent menu data.
#
# The scratch directory of the run is inside the staging directory of the
# ticket, so the run leaves nothing outside of it.
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
SCRATCH="$ROOT/MewMew/Staging/TEM-0231/scratch"
mkdir -p "$SCRATCH"
WORK=$(mktemp -d "$SCRATCH/undo-config-tests.XXXXXX")
CXX=${CXX:-c++}

echo "== the tap gestures (unit test)"
"$CXX" -std=c++17 -Wall -Wextra -Werror -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_tap_gestures_test.cpp -o "$WORK/tap-gestures-test"
"$WORK/tap-gestures-test"

echo "== the rotation of the backups and the swap (file level test)"
"$CXX" -std=c++17 -Wall -Wextra -Werror -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_config_rotation_test.cpp -o "$WORK/config-rotation-test"
"$WORK/config-rotation-test" "$WORK/rotation"

echo "== the item of the menu (the persistent menu dataset)"
"$CXX" -std=c++17 -Wall -Wextra -Werror -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_undo_config_menu_test.cpp \
  NeoCSCP/platform/mac/mac_menu_data.cpp -o "$WORK/undo-config-menu-test"
"$WORK/undo-config-menu-test"

echo "== the generators of the tables of the menu (the product form of the dataset)"
python3 tools/neocscp/menu/generate_macos_menu.py --check
python3 tools/neocscp/menu/generate_macos_menu_actions.py --check
python3 tools/neocscp/menu/generate_macos_menu_per_machine.py --check

echo "the scratch directory of the run: $WORK"
echo "PASS: the tests of TEM-0231"
