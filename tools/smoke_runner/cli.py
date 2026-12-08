"""Command line entry point of the smoke test runner.

Usage::

    python -m tools.smoke_runner.cli run --profile <profile.json> \\
        --scenario <scenario.json> --workspace "$PWD" \\
        --out <evidence-root> --run-id <new-run-id>
    python -m tools.smoke_runner.cli verify --run <run-directory>
    python -m tools.smoke_runner.cli claims \\
        --claims MewMew/Staging/<ticket>/claims.json --root "$PWD"

The exit code is 0 only when the aggregate verdict is ``pass``.  A fixed run
id whose directory already exists is never overwritten: the command refuses
and exits with a non-zero status.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from typing import Any, Dict, List

from .evidence import sha256_file, verify_manifest
from .provenance import build_provenance
from .recheck import recheck_run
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
    run.add_argument("--ticket", default="", help="ticket the attempt belongs to")
    run.add_argument("--stage", default="", help="workflow stage of the attempt (worker|stage1|audit)")
    run.add_argument("--actor", default="", help="actor that executed the attempt")
    run.add_argument("--session", default="", help="workflow session of the attempt")
    run.add_argument("--claims", default=None, help="product claims document of the ticket")

    verify = sub.add_parser("verify", help="recompute the manifest and the result of a stored attempt")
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
    run_id = args.run_id
    if run_id and os.path.exists(os.path.join(os.path.abspath(args.out), run_id)):
        print(
            json.dumps(
                {
                    "error": "fixed run id already exists: the run directory is never overwritten",
                    "run_id": run_id,
                    "out": os.path.abspath(args.out),
                },
                ensure_ascii=False,
            ),
            file=sys.stderr,
        )
        return 2
    provenance: Dict[str, Any] = {}
    if args.ticket or args.stage or args.actor or args.session or args.claims:
        root = os.path.abspath(args.workspace)
        provenance = build_provenance(
            root=root,
            ticket=args.ticket,
            stage=args.stage,
            actor=args.actor,
            session=args.session,
            run_id=run_id or "",
            profile_path=profile_path,
            profile=profile,
            scenario_paths=[scenario_path],
            claims_path=args.claims,
            baseline_actor=args.actor or None,
        )
    outcome = run_scenario(
        profile,
        scenario,
        os.path.abspath(args.out),
        scenario_dir=scenario_dir,
        workspace=os.path.abspath(args.workspace),
        profile_path=profile_path,
        run_id=run_id,
        provenance=provenance,
        scenario_document=scenario.raw,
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
    if outcome.get("run_record"):
        summary["run_record"] = os.path.join(outcome["run_dir"], "run_record.json")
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
    recomputed = recheck_run(run_dir)
    summary["recheck"] = {
        "ok": recomputed.get("ok"),
        "stored_verdict": recomputed.get("stored_verdict"),
        "recomputed_verdict": recomputed.get("recomputed_verdict"),
        "verdict_matches": recomputed.get("verdict_matches"),
        "observations": recomputed.get("observations"),
        "mismatches": recomputed.get("mismatches"),
        "reason_codes": recomputed.get("reason_codes"),
    }
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    ok = (
        summary.get("verdict") == "pass"
        and bool(summary["manifest"].get("ok"))
        and bool(recomputed.get("ok"))
    )
    return 0 if ok else 1


def _claims(args: argparse.Namespace) -> int:
    with open(args.claims, "r", encoding="utf-8") as handle:
        document = json.load(handle)
    if not isinstance(document, list):
        print(
            json.dumps({"error": "the claims document must be an array of claim objects"}),
            file=sys.stderr,
        )
        return 2
    root = os.path.abspath(args.root)
    rows: List[Dict[str, Any]] = []
    schema_errors: List[str] = []
    for index, claim in enumerate(document):
        if not isinstance(claim, dict):
            schema_errors.append(f"claims[{index}]: the claim is not an object")
            continue
        kind = claim.get("kind")
        path = claim.get("path")
        expected = claim.get("expected_sha256")
        if kind != "file_hash":
            schema_errors.append(f"claims[{index}]: kind {kind!r} is not 'file_hash'")
        if not isinstance(path, str) or not path:
            schema_errors.append(f"claims[{index}]: the path is missing")
            continue
        if not isinstance(expected, str) or len(expected) != 64 or expected != expected.lower():
            schema_errors.append(f"claims[{index}]: expected_sha256 is not 64 lowercase hex characters")
            continue
        absolute = os.path.join(root, path)
        actual = sha256_file(absolute) if os.path.isfile(absolute) else None
        rows.append(
            {
                "path": path,
                "expected_sha256": expected,
                "actual_sha256": actual,
                "matches": actual == expected,
            }
        )
    all_match = bool(rows) and all(row["matches"] for row in rows) and not schema_errors
    print(
        json.dumps(
            {
                "claims": rows,
                "claims_sha256": sha256_file(os.path.abspath(args.claims)),
                "schema_errors": schema_errors,
                "all_match": all_match,
            },
            ensure_ascii=False,
            indent=2,
        )
    )
    return 0 if all_match else 1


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
