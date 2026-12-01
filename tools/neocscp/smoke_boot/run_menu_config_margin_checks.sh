#!/bin/bash
# TEM-0182 margin persistence checks: read/write_mac_menu_config + MacMenuConfigPort.
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT="$PWD"
STAGE="MewMew/Staging/TEM-0182"
SCRATCH="$ROOT/$STAGE/scratch"
BIN="$SCRATCH/test_menu_config_margins"
WORK="$SCRATCH/work"

mkdir -p "$SCRATCH"

c++ -std=c++20 -O1 -INeoCSCP/include -INeoCSCP \
  tools/neocscp/smoke_boot/test_menu_config_margins.cpp \
  NeoCSCP/platform/mac/mac_menu_config.cpp \
  -o "$BIN" || { echo "RESULT: FAIL (unit build)"; exit 1; }

"$BIN" "$WORK" || { echo "RESULT: FAIL (unit checks)"; exit 1; }
echo "RESULT: PASS"
