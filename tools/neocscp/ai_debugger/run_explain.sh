#!/bin/bash
# run_explain.sh <current-observation.json> [previous-observation.json]
set -euo pipefail
cd "$(dirname "$0")/../../.." || exit 2
if [[ $# -lt 1 || $# -gt 2 ]]; then
  echo "usage: run_explain.sh <current-observation.json> [previous-observation.json]" >&2
  exit 2
fi
args=("$1")
if [[ $# -eq 2 ]]; then
  args+=(--before "$2")
fi
exec python3 tools/neocscp/ai_debugger/explain_observations.py "${args[@]}"
