#!/bin/bash
# run_format_observation.sh <bundle_dir> [previous_bundle_dir]
#
# Builds the observation formatter and prints the
# cscp.debug.observation/v1 document for one catalog.dump acquisition
# bundle (optionally against a previous bundle of the same target
# for changed_fields).
set -euo pipefail
cd "$(dirname "$0")/../../.." || exit 2
if [ $# -lt 1 ] || [ $# -gt 2 ]; then
  echo "usage: run_format_observation.sh <bundle_dir> [previous_bundle_dir]" >&2
  exit 2
fi
BUILD_DIR="$(mktemp -d)"
trap 'rm -rf "$BUILD_DIR"' EXIT
c++ -std=c++20 -O1 -Wall -Wextra -Werror -INeoCSCP/include -INeoCSCP \
  tools/neocscp/decoder_replay/format_observation.cpp \
  NeoCSCP/src/semantic/semantic_decoder.cpp \
  -o "$BUILD_DIR/format_observation"
"$BUILD_DIR/format_observation" "$@"
