#!/bin/bash
# Smoke suite runner: runs the four control-plane smoke scenarios
# (boot, input, memory, screen) as one verification trial for a
# ticket, following the TEM-0101 integration design
# (docs/m6-ticket-verification-design.md).
#
# Usage:
#   run_smoke_suite.sh <ticket> <stage> <run-id> <evidence-root>
#
#   <stage> is one of: worker | stage1 | audit
#   Evidence lands in <evidence-root>/<stage>/<scenario>/<run-id>/
#   with the raw console log and the scenario's own result JSON.
#   A run record and a manifest (relative paths, sizes, SHA-256)
#   are written next to the stage directory:
#     <evidence-root>/<stage>-<run-id>-record.json
#     <evidence-root>/<stage>-<run-id>-manifest.json
#
# Verdict propagation (design section 5): a required scenario that
# fails makes the aggregate "fail"; a required scenario that did
# not run makes it "blocked"; otherwise "pass". Exit code is 0 only
# when the aggregate is "pass".
set -u
if [ $# -ne 4 ]; then
  echo "usage: $0 <ticket> <stage> <run-id> <evidence-root>" >&2
  exit 2
fi
TICKET="$1"
STAGE="$2"
RUN_ID="$3"
EVIDENCE_ROOT="$4"
case "$STAGE" in
  worker|stage1|audit) ;;
  *) echo "stage must be worker, stage1 or audit" >&2; exit 2 ;;
esac

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
BUILD_DIR="${SMOKE_BUILD_DIR:-$EVIDENCE_ROOT/.build}"
export SMOKE_BUILD_DIR="$BUILD_DIR"
ACTOR_NAME="${SMOKE_ACTOR:-$(whoami)}"
STARTED="$(date -u +%Y-%m-%dT%H:%M:%SZ)"

mkdir -p "$EVIDENCE_ROOT/$STAGE"

SCENARIOS="boot input memory screen"
RESULT_FILES="smoke-result.json smoke-input-result.json smoke-memory-result.json smoke-screen-result.json"

verdicts=""
for scenario in $SCENARIOS; do
  case "$scenario" in
    boot)   runner="run_smoke_boot.sh";   result_file="smoke-result.json" ;;
    input)  runner="run_smoke_input.sh";  result_file="smoke-input-result.json" ;;
    memory) runner="run_smoke_memory.sh"; result_file="smoke-memory-result.json" ;;
    screen) runner="run_smoke_screen.sh"; result_file="smoke-screen-result.json" ;;
  esac
  out_dir="$EVIDENCE_ROOT/$STAGE/smoke-$scenario/$RUN_ID"
  rm -rf "$out_dir"
  mkdir -p "$out_dir"
  echo "=== scenario smoke-$scenario -> $out_dir"
  if bash "$SCRIPT_DIR/$runner" "$out_dir" > "$out_dir/console.log" 2>&1; then
    rc=0
  else
    rc=$?
  fi
  verdict="not_run"
  if [ -f "$out_dir/$result_file" ]; then
    if grep -q '"checks_failed": 0' "$out_dir/$result_file"; then
      verdict="pass"
    else
      verdict="fail"
    fi
  elif [ $rc -ne 0 ]; then
    verdict="fail"
  fi
  echo "    verdict: $verdict"
  verdicts="$verdicts $scenario:$verdict"
done

FINISHED="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
export TICKET STAGE RUN_ID ACTOR_NAME STARTED FINISHED EVIDENCE_ROOT ROOT verdicts
python3 - <<'PYEOF'
import hashlib, json, os

root = os.environ["ROOT"]
ev_root = os.environ["EVIDENCE_ROOT"]
stage = os.environ["STAGE"]
run_id = os.environ["RUN_ID"]

def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()

products = [
    "tools/neocscp/smoke_boot/smoke_boot.mm",
    "tools/neocscp/smoke_boot/smoke_input.mm",
    "tools/neocscp/smoke_boot/smoke_memory.mm",
    "tools/neocscp/smoke_boot/smoke_screen.mm",
    "tools/neocscp/smoke_boot/run_smoke_boot.sh",
    "tools/neocscp/smoke_boot/run_smoke_input.sh",
    "tools/neocscp/smoke_boot/run_smoke_memory.sh",
    "tools/neocscp/smoke_boot/run_smoke_screen.sh",
    "tools/neocscp/smoke_boot/run_smoke_suite.sh",
    "tools/neocscp/smoke_boot/reference/x1turbo_ipl_scale025.png",
]
product_hashes = {}
for rel in products:
    p = os.path.join(root, rel)
    product_hashes[rel] = sha(p) if os.path.exists(p) else None

scenarios = {}
aggregate = "pass"
for pair in os.environ["verdicts"].split():
    name, verdict = pair.split(":", 1)
    scenarios["smoke-" + name] = verdict
    if verdict == "fail":
        aggregate = "fail"
    elif verdict in ("not_run", "blocked") and aggregate == "pass":
        aggregate = "blocked"

record = {
    "ticket": os.environ["TICKET"],
    "stage": stage,
    "run_id": run_id,
    "actor": os.environ["ACTOR_NAME"],
    "started_utc": os.environ["STARTED"],
    "finished_utc": os.environ["FINISHED"],
    "profile": "x1turbo (NeoCSCP/home ROM set, deterministic scenarios TEM-0104..0107)",
    "product_hashes": product_hashes,
    "scenarios": scenarios,
    "aggregate": aggregate,
}
record_path = os.path.join(ev_root, f"{stage}-{run_id}-record.json")
with open(record_path, "w") as f:
    json.dump(record, f, indent=2)
    f.write("\n")

stage_dir = os.path.join(ev_root, stage)
entries = []
for dirpath, _dirnames, filenames in os.walk(stage_dir):
    for name in sorted(filenames):
        p = os.path.join(dirpath, name)
        entries.append({
            "path": os.path.relpath(p, ev_root),
            "bytes": os.path.getsize(p),
            "sha256": sha(p),
        })
entries.sort(key=lambda e: e["path"])
manifest = {"ticket": os.environ["TICKET"], "stage": stage, "run_id": run_id,
            "files": entries}
manifest_path = os.path.join(ev_root, f"{stage}-{run_id}-manifest.json")
with open(manifest_path, "w") as f:
    json.dump(manifest, f, indent=2)
    f.write("\n")
print("record:", record_path)
print("manifest:", manifest_path, "sha256:", sha(manifest_path))
print("AGGREGATE:", aggregate)
PYEOF
AGGREGATE="$(python3 -c "
import json, os
with open(os.path.join(os.environ['EVIDENCE_ROOT'], os.environ['STAGE'] + '-' + os.environ['RUN_ID'] + '-record.json')) as f:
    print(json.load(f)['aggregate'])
")"
echo "SUITE RESULT: $AGGREGATE (ticket $TICKET, stage $STAGE, run $RUN_ID)"
[ "$AGGREGATE" = "pass" ]
