#!/bin/sh
# Portable policy test; AppKit build and UI behavior require macOS.
set -eu
ROOT=$(git rev-parse --show-toplevel)
cd "$ROOT"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/tem0197-tests.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
CXX=${CXX:-c++}
"$CXX" -std=c++17 -Wall -Wextra -Werror -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_quit_confirmation_test.cpp -o "$TMP/quit-test"
"$TMP/quit-test"
"$CXX" -std=c++17 -Wall -Wextra -Werror -I NeoCSCP/platform/mac -I NeoCSCP/include \
  NeoCSCP/platform/mac/tests/mac_presented_readback_test.cpp \
  NeoCSCP/platform/mac/software_surface.cpp -o "$TMP/readback-test"
"$TMP/readback-test"
