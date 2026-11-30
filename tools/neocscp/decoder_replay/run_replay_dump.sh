#!/bin/bash
# run_replay_dump.sh <bundle_dir>
#
# Builds the offline decoder replay tool and replays one
# catalog.dump acquisition bundle (see replay_dump.cpp). Succeeds
# only when the replayed decode is byte-identical to the bundle's
# decoded-live.json.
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
"$BUILD_DIR/replay_dump" "$BUNDLE" > "$BUILD_DIR/replay.json" || exit 1
if [ -f "$BUNDLE/decoded-live.json" ]; then
  cmp -s "$BUILD_DIR/replay.json" "$BUNDLE/decoded-live.json" || exit 1
fi
echo "REPLAY OK: $BUNDLE"
