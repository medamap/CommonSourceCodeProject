#!/bin/bash
# Integration entry point of the smoke suite for the ticket verification flow.
#
# Usage:
#   run_smoke_suite.sh <ticket> <stage> <run-id> <evidence-root>
#
#   <stage> is one of: worker | stage1 | audit
#
# The four control-plane smoke observations (boot, key input, memory, screen)
# are executed against the fixed profile v1 through the runner entry point
# of the design:
#
#   python3 -m tools.smoke_runner.cli run --profile <profile.json> \
#       --scenario <scenario.json> --workspace "$PWD" --out <evidence-root> \
#       --run-id <new-run-id>
#
# Every stage writes its own directory below the evidence root:
#
#   <evidence-root>/<stage>/<observation>/<run-id>/   the raw evidence of one observation
#   <evidence-root>/<stage>/<run-id>-record.json      the run record (provenance, verdicts)
#   <evidence-root>/<stage>/<run-id>-manifest.json    the manifest of the produced files
#   <evidence-root>/<stage>/<run-id>-manifest.sha256  the hash of the manifest
#
# The exit code is 0 only when the aggregate verdict of the stage is "pass".
# A fixed run id whose directory already exists is never overwritten.
# stage1 and audit refuse the worker evidence directory as their output
# destination and require a fresh one.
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
PROFILE="${SMOKE_PROFILE:-MewMew/Staging/TEM-0207/candidate/profile-v1.json}"
ACTOR_NAME="${SMOKE_ACTOR:-$(whoami)}"
SESSION_NAME="${SMOKE_SESSION:-}"

CLAIMS="${SMOKE_CLAIMS:-}"
if [ -z "$CLAIMS" ] && [ -f "$ROOT/MewMew/Staging/$TICKET/claims.json" ]; then
  CLAIMS="$ROOT/MewMew/Staging/$TICKET/claims.json"
fi

cd "$ROOT" || exit 2
echo "=== ticket=$TICKET stage=$STAGE run-id=$RUN_ID evidence-root=$EVIDENCE_ROOT"
echo "=== profile: $PROFILE"

exec python3 -m tools.smoke_runner.suite \
  --ticket "$TICKET" \
  --stage "$STAGE" \
  --run-id "$RUN_ID" \
  --evidence-root "$EVIDENCE_ROOT" \
  --profile "$PROFILE" \
  --actor "$ACTOR_NAME" \
  --session "$SESSION_NAME" \
  ${CLAIMS:+--claims "$CLAIMS"} \
  --root "$ROOT"
