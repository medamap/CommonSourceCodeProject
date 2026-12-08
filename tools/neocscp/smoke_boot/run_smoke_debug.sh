#!/bin/bash
# Builds and runs the X1turbo boot smoke scenario (TEM-0104).
#
#   run_smoke_debug.sh [evidence_dir]
#
# Builds the application objects with the standard bundle builder,
# compiles tools/neocscp/smoke_boot/smoke_debug.mm against them, runs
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
  -c tools/neocscp/smoke_boot/smoke_debug.mm -o "$BUILD_DIR/smoke_boot.o" || exit 2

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
  -o "$BUILD_DIR/smoke_debug" || exit 2

"$BUILD_DIR/smoke_debug" "$EVIDENCE"

# --- Debug session assembly (TEM-0112) -----------------------------
if ! grep -q '"checks_failed": 0' "$EVIDENCE/smoke-result.json"; then
  echo "DEBUG RESULT: FAIL (harness checks failed)"
  exit 1
fi
FORMAT_SRC="tools/neocscp/decoder_replay/format_observation.cpp"
if [ ! -f "$FORMAT_SRC" ]; then
  echo "DEBUG RESULT: FAIL (formatter source missing)"
  exit 1
fi
c++ -std=c++20 -O1 -INeoCSCP/include -INeoCSCP \
  "$FORMAT_SRC" NeoCSCP/src/semantic/semantic_decoder.cpp \
  -o "$BUILD_DIR/format_observation" || { echo "DEBUG RESULT: FAIL (build)"; exit 1; }

ACQ="$EVIDENCE/acquisition"
"$BUILD_DIR/format_observation" "$ACQ/pc-after" "$ACQ/pc-before" \
  > "$EVIDENCE/observation-pc.json" || { echo "DEBUG RESULT: FAIL (pc format)"; exit 1; }
"$BUILD_DIR/format_observation" "$ACQ/crtc-regs" \
  > "$EVIDENCE/observation-crtc.json" || { echo "DEBUG RESULT: FAIL (crtc format)"; exit 1; }
"$BUILD_DIR/format_observation" "$ACQ/ipl-page0" \
  > "$EVIDENCE/observation-ipl.json" || { echo "DEBUG RESULT: FAIL (ipl format)"; exit 1; }

python3 - "$EVIDENCE" <<'PYEOF'
import json, sys
ev = sys.argv[1]
result = json.load(open(ev + "/smoke-result.json"))
pc = json.load(open(ev + "/observation-pc.json"))
crtc = json.load(open(ev + "/observation-crtc.json"))
ipl = json.load(open(ev + "/observation-ipl.json"))
changes = []
for obs in (pc, crtc, ipl):
    for c in obs["changed_fields"]:
        changes.append({
            "device_key": obs["target"]["device_key"],
            "target_key": obs["target"]["target_key"],
            "key": c["key"], "meaning": c["meaning"],
            "before": c["before"], "after": c["after"],
        })
session = {
    "format": "cscp.debug.session/v1",
    "observations": [pc, crtc, ipl],
    "changes": changes,
}
json.dump(session, open(ev + "/debug-session.json", "w"), indent=1)
pc_changes = [c for c in changes
              if c["device_key"] == "z80_0" and c["target_key"] == "pc"]
assert len(pc_changes) == 1, "session tracks the pc change"
assert pc_changes[0]["before"]["formatted"] == result["z80_pc_before"]
assert pc_changes[0]["after"]["formatted"] == result["z80_pc_after"]
assert len(crtc["relevant_fields"]) == 18, "crtc state read"
assert ipl["bytes"]["byte_count"] == 256, "ipl region read"
assert ipl["target"]["target_key"] == "ipl.page0"
print("DEBUG SESSION CHECKS: ALL PASS")
PYEOF
if [ $? -ne 0 ]; then
  echo "DEBUG RESULT: FAIL"
  exit 1
fi
echo "DEBUG RESULT: PASS"
