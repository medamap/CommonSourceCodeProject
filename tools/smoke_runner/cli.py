"""Command line entry point of the smoke test runner.

Usage::

    python -m tools.smoke_runner.cli run --profile <profile.json> \\
        --scenario <scenario.json> --out <evidence-root>
    python -m tools.smoke_runner.cli verify --run <run-directory>
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from typing import Any, Dict, List

from .evidence import sha256_file, verify_manifest
from .runner import RunnerError, run_scenario
from .scenario import ScenarioError, load_profile, load_scenario


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="tools.smoke_runner.cli")
    sub = parser.add_subparsers(dest="command", required=True)

    run = sub.add_parser("run", help="run one scenario and store the evidence")
    run.add_argument("--profile", required=True, help="profile document")
    run.add_argument("--scenario", required=True, help="scenario document")
    run.add_argument("--out", required=True, help="evidence root directory (new run directory is created inside)")
    run.add_argument("--workspace", default=os.getcwd(), help="working directory of the launched host")
    run.add_argument("--run-id", default=None, help="fixed run identifier")

    verify = sub.add_parser("verify", help="verify the manifest of a stored attempt")
    verify.add_argument("--run", required=True, help="run directory")

    claims = sub.add_parser("claims", help="verify the file_hash claims of a ticket")
    claims.add_argument("--claims", required=True, help="claims document")
    claims.add_argument("--root", default=os.getcwd(), help="checkout root of the product paths")
    return parser


def _run(args: argparse.Namespace) -> int:
    scenario_path = os.path.abspath(args.scenario)
    scenario_dir = os.path.dirname(scenario_path)
    profile_path = os.path.abspath(args.profile)
    profile = load_profile(profile_path)
    scenario = load_scenario(scenario_path)
    outcome = run_scenario(
        profile,
        scenario,
        os.path.abspath(args.out),
        scenario_dir=scenario_dir,
        workspace=os.path.abspath(args.workspace),
        profile_path=profile_path,
        run_id=args.run_id,
    )
    summary: Dict[str, Any] = {
        "run_dir": outcome["run_dir"],
        "run_id": outcome["run_id"],
        "verdict": outcome["verdict"],
        "manifest_sha256": outcome["manifest_sha256"],
        "observations": {
            name: entry["verdict"] for name, entry in outcome["result"]["observations"].items()
        },
        "reason_codes": outcome["result"]["reason_codes"],
    }
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0 if outcome["verdict"] == "pass" else 1


def _verify(args: argparse.Namespace) -> int:
    run_dir = os.path.abspath(args.run)
    result_path = os.path.join(run_dir, "result.json")
    summary: Dict[str, Any] = {"run_dir": run_dir}
    if os.path.isfile(result_path):
        with open(result_path, "r", encoding="utf-8") as handle:
            result = json.load(handle)
        summary["verdict"] = result.get("verdict")
        summary["observations"] = {
            name: entry.get("verdict") for name, entry in (result.get("observations") or {}).items()
        }
    else:
        summary["verdict"] = "missing_result"
    summary["manifest"] = verify_manifest(run_dir)
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    ok = summary.get("verdict") == "pass" and summary["manifest"].get("ok")
    return 0 if ok else 1


def _claims(args: argparse.Namespace) -> int:
    with open(args.claims, "r", encoding="utf-8") as handle:
        document = json.load(handle)
    root = os.path.abspath(args.root)
    rows: List[Dict[str, Any]] = []
    for claim in document:
        path = os.path.join(root, claim["path"])
        actual = sha256_file(path) if os.path.isfile(path) else None
        rows.append(
            {
                "path": claim["path"],
                "expected_sha256": claim["expected_sha256"],
                "actual_sha256": actual,
                "matches": actual == claim["expected_sha256"],
            }
        )
    print(json.dumps({"claims": rows, "all_match": all(row["matches"] for row in rows)}, indent=2))
    return 0 if all(row["matches"] for row in rows) else 1


def main(argv: List[str] | None = None) -> int:
    parser = _build_parser()
    args = parser.parse_args(argv)
    try:
        if args.command == "run":
            return _run(args)
        if args.command == "verify":
            return _verify(args)
        if args.command == "claims":
            return _claims(args)
    except (RunnerError, ScenarioError) as exc:
        print(json.dumps({"error": str(exc)}, ensure_ascii=False), file=sys.stderr)
        return 2
    parser.error(f"unknown command {args.command!r}")
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
