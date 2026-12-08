#!/bin/bash
# Builds and runs the X1turbo boot smoke scenario (TEM-0104).
#
#   run_smoke_dump.sh [evidence_dir]
#
# Builds the application objects with the standard bundle builder,
# compiles tools/neocscp/smoke_boot/smoke_dump.mm against them, runs
# the scenario against the real ROM home, and leaves the evidence
# (spool transcript, screenshot PNGs, smoke-result.json) in
# evidence_dir. Exit code is the scenario's: 0 = boot confirmed.
set -u
cd "$(dirname "$0")/../../.." || exit 2
ROOT="$PWD"
EVIDENCE="${1:-$ROOT/tools/neocscp/smoke_boot/evidence}"
BUILD_DIR="${SMOKE_BUILD_DIR:-$ROOT/tools/neocscp/smoke_boot/.build}"
# The core VM resolves its ROM files in the home itself (TEM-0246): the ROM
# files are read from <rom_home>/<file>, on the same level as the media
# folders.
# The default is the checkout home the application itself runs with.
export NEO_CSCP_X1_ROM_HOME="${NEO_CSCP_X1_ROM_HOME:-$ROOT/NeoCSCP/home}"

mkdir -p "$EVIDENCE" "$BUILD_DIR/obj"

if [ ! -f "$BUILD_DIR/obj/mac_shell.o" ]; then
  python3 tools/neocscp/mac_app_bundle.py build-x1turbo \
    --out-dir "$BUILD_DIR" --obj-dir "$BUILD_DIR/obj" > "$BUILD_DIR/build.log" 2>&1 || {
    echo "app build failed; see $BUILD_DIR/build.log"
    exit 2
  }
fi

clang++ -std=c++17 -Wall -Wextra -Werror -fobjc-arc -fobjc-exceptions \
  -INeoCSCP/include -INeoCSCP -INeoCSCP/render -INeoCSCP/platform/mac \
  -c tools/neocscp/smoke_boot/smoke_dump.mm -o "$BUILD_DIR/smoke_boot.o" || exit 2

# mac_main_entry.o carries the application entry point; the scenario
# has its own main, so it links the no-entry twin mac_main.o instead.
OBJS=()
for o in "$BUILD_DIR/obj"/*.o; do
  if [ "$(basename "$o")" != "mac_main_entry.o" ]; then
    OBJS+=("$o")
  fi
done
clang++ "$BUILD_DIR/smoke_boot.o" "${OBJS[@]}" \
  -framework Foundation -framework Metal -framework Cocoa -framework QuartzCore \
  -framework CoreVideo -framework CoreText -framework CoreGraphics \
  -framework AudioToolbox \
  -o "$BUILD_DIR/smoke_dump" || exit 2

"$BUILD_DIR/smoke_dump" "$EVIDENCE"

# The harness must have passed before replay results mean anything.
if ! grep -q '"checks_failed": 0' "$EVIDENCE/smoke-result.json"; then
  echo "REPLAY RESULT: FAIL (harness checks failed)"
  exit 1
fi

# --- Offline replay of the acquisition bundles (TEM-0110) ---------
# The harness saved one bundle per dump under
# $EVIDENCE/acquisition/<name>/. Rebuild the decoder replay tool and
# require: (1) both bundles replay byte-identically to the live
# decode, (2) a tampered byte is refused, (3) a stale catalog digest
# is refused.
REPLAY_SRC="tools/neocscp/decoder_replay/replay_dump.cpp"
if [ ! -f "$REPLAY_SRC" ]; then
  echo "REPLAY RESULT: FAIL (replay tool source missing)"
  exit 1
fi
c++ -std=c++20 -O1 -INeoCSCP/include -INeoCSCP \
  "$REPLAY_SRC" NeoCSCP/src/semantic/semantic_decoder.cpp \
  -o "$BUILD_DIR/replay_dump" || { echo "REPLAY RESULT: FAIL (build)"; exit 1; }

replay_fail=0
for bundle in crtc-regs z80-pc; do
  B="$EVIDENCE/acquisition/$bundle"
  if "$BUILD_DIR/replay_dump" "$B" > "$EVIDENCE/replay-$bundle.json" 2>&1 \
     && cmp -s "$EVIDENCE/replay-$bundle.json" "$B/decoded-live.json"; then
    echo "REPLAY $bundle: BYTE-IDENTICAL"
  else
    echo "REPLAY $bundle: FAIL"
    replay_fail=1
  fi
done

TAMPER="$EVIDENCE/acquisition/tampered"
rm -rf "$TAMPER"
cp -R "$EVIDENCE/acquisition/crtc-regs" "$TAMPER"
printf '\xff' | dd of="$TAMPER/dump.bin" bs=1 seek=0 count=1 conv=notrunc 2>/dev/null
if "$BUILD_DIR/replay_dump" "$TAMPER" > "$EVIDENCE/replay-tampered.txt" 2>&1; then
  echo "REPLAY TAMPER: FAIL (tampered bytes were decoded)"
  replay_fail=1
else
  grep -q "REFUSED" "$EVIDENCE/replay-tampered.txt" \
    && echo "REPLAY TAMPER: REFUSED AS REQUIRED" \
    || { echo "REPLAY TAMPER: FAIL (no refusal message)"; replay_fail=1; }
fi

STALE="$EVIDENCE/acquisition/stale"
rm -rf "$STALE"
cp -R "$EVIDENCE/acquisition/crtc-regs" "$STALE"
python3 - "$STALE/catalog.json" <<'PYEOF'
import sys
p = sys.argv[1]
text = open(p).read()
i = text.find('"digest":"')
assert i != -1
j = i + len('"digest":"')
replacement = '0' if text[j] != '0' else '1'
open(p, 'w').write(text[:j] + replacement + text[j + 1:])
PYEOF
if "$BUILD_DIR/replay_dump" "$STALE" > "$EVIDENCE/replay-stale.txt" 2>&1; then
  echo "REPLAY STALE: FAIL (stale catalog was accepted)"
  replay_fail=1
else
  grep -q "REFUSED" "$EVIDENCE/replay-stale.txt" \
    && echo "REPLAY STALE: REFUSED AS REQUIRED" \
    || { echo "REPLAY STALE: FAIL (no refusal message)"; replay_fail=1; }
fi

if [ "$replay_fail" -ne 0 ]; then
  echo "REPLAY RESULT: FAIL"
  exit 1
fi
echo "REPLAY RESULT: PASS"
