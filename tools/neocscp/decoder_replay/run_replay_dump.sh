#!/bin/bash
# run_replay_dump.sh <bundle_dir>
#
# Builds the offline decoder replay tool and writes only the replayed JSON to
# stdout.  Callers compare it with decoded-live.json, per the decoder
# connection design.  Refusals are emitted by replay_dump and return non-zero.
set -u
cd "$(dirname "$0")/../../.." || exit 2
if [ $# -ne 1 ]; then
  echo "usage: run_replay_dump.sh <bundle_dir>" >&2
  exit 2
fi
BUNDLE="$1"
BUILD_DIR="$(mktemp -d)"
trap 'rm -rf "$BUILD_DIR"' EXIT
c++ -std=c++20 -O1 -INeoCSCP/include -INeoCSCP \
  tools/neocscp/decoder_replay/replay_dump.cpp \
  NeoCSCP/src/semantic/semantic_decoder.cpp \
  -o "$BUILD_DIR/replay_dump" || exit 2
exec "$BUILD_DIR/replay_dump" "$BUNDLE"
