#!/bin/sh
# The policy test of the placement and the name of the screenshot
# (TEM-0298).  Portable unit test only; it does not replace the macOS app
# build and the end-to-end checks of the real app.
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/tem0298-tests.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
CXX=${CXX:-c++}
"$CXX" -std=c++17 -Wall -Wextra -Werror -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_screenshot_test.cpp -o "$TMP/screenshot-test"
"$TMP/screenshot-test"
