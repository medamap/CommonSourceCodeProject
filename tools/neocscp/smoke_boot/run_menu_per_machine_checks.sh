#!/bin/bash
# The checks of the per-machine menus of the Mac version (TEM-0248).
#
# The checks read the tables of the product (the generated translation units
# of the menu data) and check the contract of the ticket: the pc8801ma and
# the mz700 show their own registered menu, the x1turbo keeps the shared
# dataset, and the platform layer is shown once.
#
# The work directory of the check is fresh for every run (nothing is
# deleted).
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT="$PWD"
STAGE="MewMew/Staging/TEM-0248"
WORK_ROOT="${NEO_CSCP_MENU_CHECKS_WORK:-$ROOT/$STAGE/scratch}"
STAMP="$(date +%Y%m%d-%H%M%S)-$$"
WORK="$WORK_ROOT/menu-$STAMP"
mkdir -p "$WORK_ROOT" "$WORK"

echo "menu checks: work directory $WORK"

c++ -std=c++20 -O1 -INeoCSCP -INeoCSCP/include -INeoCSCP/platform/mac \
  tools/neocscp/smoke_boot/test_menu_per_machine.cpp \
  NeoCSCP/platform/mac/mac_menu_data.cpp \
  NeoCSCP/platform/mac/mac_menu_data_per_machine.cpp \
  -o "$WORK/test_menu_per_machine" || {
    echo "MENU RESULT: FAIL (unit build)"
    exit 1
  }

"$WORK/test_menu_per_machine" || {
    echo "MENU RESULT: FAIL"
    exit 1
}

# The generated tables must be the tables of their generators.
python3 tools/neocscp/menu/generate_macos_menu.py --check || {
    echo "MENU RESULT: FAIL (the shared table is not the generated table)"
    exit 1
}
python3 tools/neocscp/menu/generate_macos_menu_actions.py --check || {
    echo "MENU RESULT: FAIL (the action table is not the generated table)"
    exit 1
}
python3 tools/neocscp/menu/generate_macos_menu_per_machine.py --check || {
    echo "MENU RESULT: FAIL (the per-machine tables are not the generated tables)"
    exit 1
}

echo "MENU RESULT: PASS"
