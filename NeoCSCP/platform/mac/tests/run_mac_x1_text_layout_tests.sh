#!/bin/sh
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/tem0412-x1-text-layout.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
CXX=${CXX:-c++}
"$CXX" -std=c++17 -Wall -Wextra -Werror \
  -I NeoCSCP/platform/mac \
  NeoCSCP/platform/mac/tests/mac_x1_text_layout_test.cpp \
  -o "$TMP/mac-x1-text-layout-test"
"$TMP/mac-x1-text-layout-test"
