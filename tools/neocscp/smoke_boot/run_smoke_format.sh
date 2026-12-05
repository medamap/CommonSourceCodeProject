#!/bin/bash
# Builds and runs the X1turbo boot smoke scenario (TEM-0104).
#
#   run_smoke_format.sh [evidence_dir]
#
# Builds the application objects with the standard bundle builder,
# compiles tools/neocscp/smoke_boot/smoke_format.mm against them, runs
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
  -c tools/neocscp/smoke_boot/smoke_format.mm -o "$BUILD_DIR/smoke_boot.o" || exit 2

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
  -o "$BUILD_DIR/smoke_format" || exit 2

"$BUILD_DIR/smoke_format" "$EVIDENCE"

# --- Observation formatting checks (TEM-0111) -----------------------
if ! grep -q '"checks_failed": 0' "$EVIDENCE/smoke-result.json"; then
  echo "FORMAT RESULT: FAIL (harness checks failed)"
  exit 1
fi
FORMAT_SRC="tools/neocscp/decoder_replay/format_observation.cpp"
if [ ! -f "$FORMAT_SRC" ]; then
  echo "FORMAT RESULT: FAIL (formatter source missing)"
  exit 1
fi
c++ -std=c++20 -O1 -INeoCSCP/include -INeoCSCP \
  "$FORMAT_SRC" NeoCSCP/src/semantic/semantic_decoder.cpp \
  -o "$BUILD_DIR/format_observation" || { echo "FORMAT RESULT: FAIL (build)"; exit 1; }

ACQ="$EVIDENCE/acquisition"
"$BUILD_DIR/format_observation" "$ACQ/pc-after" "$ACQ/pc-before" \
  > "$EVIDENCE/observation-pc.json" || { echo "FORMAT RESULT: FAIL (pc format)"; exit 1; }
"$BUILD_DIR/format_observation" "$ACQ/crtc-regs" \
  > "$EVIDENCE/observation-crtc.json" || { echo "FORMAT RESULT: FAIL (crtc format)"; exit 1; }

SYNTH="$EVIDENCE/synthetic-bundle"
rm -rf "$SYNTH"
cp -R "$ACQ/crtc-regs" "$SYNTH"
python3 - "$SYNTH/decoded-live.json" <<'PYEOF'
import json, sys
p = sys.argv[1]
d = json.load(open(p))
d["truncated"] = True
d["entries"][0]["fields"][0]["valid"] = False
d["entries"][1]["fields"].append(
    {"key": "mystery", "valid": True, "raw_unsigned": 7, "formatted": "7"})
json.dump(d, open(p, "w"))
PYEOF
"$BUILD_DIR/format_observation" "$SYNTH" \
  > "$EVIDENCE/observation-synthetic.json" || { echo "FORMAT RESULT: FAIL (synthetic format)"; exit 1; }

python3 - "$EVIDENCE" <<'PYEOF'
import json, sys
ev = sys.argv[1]
result = json.load(open(ev + "/smoke-result.json"))
pc = json.load(open(ev + "/observation-pc.json"))
assert pc["format"] == "cscp.debug.observation/v1", "format id"
assert pc["target"]["target_key"] == "pc", "pc target"
assert pc["provider_status"]["inferred"] is False, "provider status recorded"
assert pc["frame_index"] is not None, "frame recorded"
changed = [c for c in pc["changed_fields"] if c["key"] == "value"]
assert len(changed) == 1, "pc in changed_fields"
assert changed[0]["before"]["formatted"] == result["z80_pc_before"], "before matches harness"
assert changed[0]["after"]["formatted"] == result["z80_pc_after"], "after matches harness"
assert changed[0]["before"]["formatted"] != changed[0]["after"]["formatted"], "pc moved"
assert len(pc["relevant_fields"]) == 1 and pc["relevant_fields"][0]["meaning"], "pc labelled"
assert pc["unknown_fields"] == [], "pc has no unknowns"
crtc = json.load(open(ev + "/observation-crtc.json"))
assert len(crtc["relevant_fields"]) == 18, "crtc 18 relevant fields"
assert crtc["changed_fields"] == [] and crtc["unknown_fields"] == [], "crtc clean"
assert crtc["bytes"]["byte_count"] == 18, "crtc byte count"
synth = json.load(open(ev + "/observation-synthetic.json"))
reasons = sorted(u["reason"] for u in synth["unknown_fields"])
assert reasons == ["invalid", "not_in_descriptor"], f"synthetic unknowns: {reasons}"
assert any(w.startswith("decode_truncated") for w in synth["warnings"]), "truncated warning"
print("FORMAT CHECKS: ALL PASS")
PYEOF
if [ $? -ne 0 ]; then
  echo "FORMAT RESULT: FAIL"
  exit 1
fi
echo "FORMAT RESULT: PASS"
