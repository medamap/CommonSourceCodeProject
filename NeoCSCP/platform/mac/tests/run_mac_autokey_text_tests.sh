#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../../" && pwd)"
test_dir="$repo_root/NeoCSCP/platform/mac/tests"
mac_dir="$repo_root/NeoCSCP/platform/mac"
tmp_dir="$(mktemp -d)"
trap 'rm -rf "$tmp_dir"' EXIT

compiler="${CXX:-clang++}"
"$compiler" -std=c++17 -Wall -Wextra -Werror \
  -I "$mac_dir" \
  "$test_dir/mac_autokey_text_test.cpp" \
  -o "$tmp_dir/mac_autokey_text_test"
"$tmp_dir/mac_autokey_text_test"
