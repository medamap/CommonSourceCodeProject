#!/bin/sh
# Portable unit tests only; this does not replace macOS app build/E2E checks.
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/tem0191-tests.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
CXX=${CXX:-c++}
FLAGS='-std=c++17 -Wall -Wextra -Werror'
"$CXX" $FLAGS -I NeoCSCP/include -I NeoCSCP/platform/mac \
  NeoCSCP/platform/mac/mac_config.cpp \
  NeoCSCP/platform/mac/tests/mac_config_process_nice_test.cpp -o "$TMP/config-test"
"$TMP/config-test"
"$CXX" $FLAGS -I NeoCSCP/include -I NeoCSCP/platform/mac \
  NeoCSCP/platform/mac/tests/mac_process_priority_test.cpp -o "$TMP/priority-test"
"$TMP/priority-test"
