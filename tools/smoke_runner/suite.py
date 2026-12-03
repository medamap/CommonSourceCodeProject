"""Integration of the four smoke observations into the ticket verification flow.

The suite entry point of the design is

.. code-block:: sh

    tools/neocscp/smoke_boot/run_smoke_suite.sh <ticket> <stage> <run-id> <evidence-root>

with ``<stage>`` in ``worker``, ``stage1`` or ``audit``.  This module holds the
behaviour behind that wrapper:

* every stage uses its own directory below the evidence root and its own
  fresh run id; the spool of a stage is never the evidence of another stage,
* a fixed run id whose directory already exists is refused, never
  overwritten,
* ``stage1`` and ``audit`` refuse the worker evidence directory as their
  output destination and require a fresh one,
* every stage writes a run record with the provenance fields of the design
  and a manifest of the produced files,
* the aggregate verdict follows the design: a failed required observation or
  a hash, correlation or provenance mismatch fails the stage, a required
  blocked or not-run observation blocks the stage,
* the workflow (KittenKitten) ticket status is recorded next to the smoke
  execution verdict and never replaces it.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time
from typing import Any, Dict, List, Optional

from .evidence import sha256_file, write_json
from .provenance import build_provenance, git_state, kk_ticket_info, utc_now_iso
from .recheck import recheck_run
from .scenario import load_profile

SUITE_SCHEMA_VERSION = 1

STAGES = ("worker", "stage1", "audit")

DEFAULT_PROFILE = "MewMew/Staging/TEM-0207/candidate/profile-v1.json"

DEFAULT_SCENARIOS = (
    ("boot", "tools/smoke_runner/scenarios/x1turbo_boot_v1.json"),
    ("input", "tools/smoke_runner/scenarios/x1turbo_key_input_v1.json"),
    ("memory", "tools/smoke_runner/scenarios/x1turbo_memory_v1.json"),
    ("screen", "tools/smoke_runner/scenarios/x1turbo_screen_v1.json"),
)

# Reason code families of the design (section 5).
REASON_FAMILIES = (
    "precondition_*",
    "transport_*",
    "protocol_*",
    "generation_*",
    "artifact_*",
    "boot_*",
    "input_*",
    "memory_*",
    "screen_*",
    "integrity_*",
    "nondeterministic_*",
)

OBSERVATION_FAMILY = {
    "boot": "boot",
    "input": "input",
    "memory": "memory",
    "screen": "screen",
}


class SuiteError(Exception):
    """Raised when the suite refuses to run."""


class Refusal(Exception):
    """Raised when a guard refuses the invocation."""

    def __init__(self, code: str, message: str) -> None:
        super().__init__(message)
        self.code = code
        self.message = message


def classify_reason(observation: str, reason_code: str) -> str:
    """Maps a reason code of a step onto a family of the design."""
    code = (reason_code or "").strip()
    if not code:
        return ""
    if code.startswith("reply_timeout") or code.startswith("launch_path") or code.startswith("inbox_write"):
        family = "transport"
    elif code.startswith("invalid_reply") or code.startswith("outer_status") or code.startswith("inner_status"):
        family = "protocol"
    elif code.startswith("field:") or code.startswith("presence:"):
        family = "protocol"
    elif code.startswith("generation"):
        family = "generation"
    elif code.startswith("artifact") or code.startswith("sidecar"):
        family = "artifact"
    elif code.startswith("region_compare") or code.startswith("data_ref"):
        family = OBSERVATION_FAMILY.get(observation, "protocol")
    else:
        family = OBSERVATION_FAMILY.get(observation, "protocol")
    return f"{family}_{code}"


def read_kk_ticket_status(ticket: str, root: str, actor: Optional[str]) -> Dict[str, Any]:
    """Reads the workflow ticket status; it is provenance, not a smoke verdict."""
    info = kk_ticket_info(ticket, root, actor)
    return {
        "status": info.get("status", "unavailable"),
        "source": "kk",
        "session": info.get("session", ""),
        "error": info.get("error", ""),
    }


def guard_output_destination(stage: str, evidence_root: str, run_id: str, scenarios: List[str]) -> None:
    """Refuses an output destination that is not fresh and stage private."""
    evidence_root = os.path.abspath(evidence_root)
    stage_dir = os.path.join(evidence_root, stage)
    worker_dir = os.path.join(evidence_root, "worker")
    if stage != "worker" and os.path.exists(worker_dir):
        raise Refusal(
            "worker_evidence_directory_reuse",
            f"the output destination {evidence_root} holds the worker evidence directory "
            f"{worker_dir}: stage1 and audit may not write into the worker evidence and "
            "require a fresh output destination",
        )
    for other in STAGES:
        if other == stage:
            continue
        other_dir = os.path.join(evidence_root, other)
        if os.path.exists(other_dir):
            raise Refusal(
                "stage_output_not_private",
                f"the evidence root already holds the {other} stage directory {other_dir}: "
                "every stage uses its own empty artifact root",
            )
    parts = os.path.abspath(evidence_root).split(os.sep)
    if "worker" in parts[:-1]:
        raise Refusal(
            "worker_evidence_directory_reuse",
            f"the output destination {evidence_root} is inside a worker evidence directory: "
            "stage1 and audit may not write into the worker evidence",
        )
    if os.path.isdir(stage_dir) and stage != "worker":
        # A stage1 or audit stage may be repeated in its own directory, but the
        # fixed run id must still be fresh.
        pass
    for observation in scenarios:
        candidate = os.path.join(stage_dir, observation, run_id)
        if os.path.exists(candidate):
            raise Refusal(
                "run_id_already_exists",
                f"the run directory {candidate} already exists: a fixed run id is never overwritten",
            )


def run_scenario_process(
    *,
    root: str,
    profile_path: str,
    scenario_path: str,
    out_dir: str,
    run_id: str,
    ticket: str,
    stage: str,
    actor: str,
    session: str,
    claims_path: Optional[str],
) -> Dict[str, Any]:
    """Runs one scenario through the runner entry point of the design."""
    command = [
        sys.executable,
        "-m",
        "tools.smoke_runner.cli",
        "run",
        "--profile",
        profile_path,
        "--scenario",
        scenario_path,
        "--workspace",
        root,
        "--out",
        out_dir,
        "--run-id",
        run_id,
        "--ticket",
        ticket,
        "--stage",
        stage,
        "--actor",
        actor,
        "--session",
        session,
    ]
    if claims_path:
        command.extend(["--claims", claims_path])
    completed = subprocess.run(
        command,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        cwd=root,
        check=False,
    )
    stdout = completed.stdout.decode("utf-8", errors="replace")
    stderr = completed.stderr.decode("utf-8", errors="replace")
    payload: Dict[str, Any] = {}
    try:
        payload = json.loads(stdout)
    except ValueError:
        payload = {"raw_stdout": stdout}
    return {
        "exit_code": completed.returncode,
        "summary": payload,
        "stderr": stderr,
    }


def aggregate_verdict(observations: List[Dict[str, Any]]) -> Dict[str, Any]:
    """Applies the verdict propagation of the design (section 5)."""
    verdicts = [entry["verdict"] for entry in observations]
    reasons: List[str] = []
    if "fail" in verdicts:
        aggregate = "fail"
    elif "blocked" in verdicts or "not_run" in verdicts:
        aggregate = "blocked"
    else:
        aggregate = "pass"
    for entry in observations:
        for code in entry.get("reason_codes", []):
            classified = classify_reason(entry["observation"], code)
            if classified and classified not in reasons:
                reasons.append(classified)
    return {"aggregate": aggregate, "reason_codes": sorted(reasons)}


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="tools.smoke_runner.suite")
    parser.add_argument("--ticket", required=True)
    parser.add_argument("--stage", required=True, choices=list(STAGES))
    parser.add_argument("--run-id", required=True)
    parser.add_argument("--evidence-root", required=True)
    parser.add_argument("--profile", default=DEFAULT_PROFILE)
    parser.add_argument("--scenario-dir", default="tools/smoke_runner/scenarios")
    parser.add_argument("--actor", default=os.environ.get("SMOKE_ACTOR", ""))
    parser.add_argument("--session", default=os.environ.get("SMOKE_SESSION", ""))
    parser.add_argument("--claims", default=None)
    parser.add_argument("--root", default=os.getcwd())
    return parser


def main(argv: List[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    root = os.path.abspath(args.root)
    stage = args.stage
    run_id = args.run_id
    ticket = args.ticket
    evidence_root = os.path.abspath(args.evidence_root)
    profile_path = args.profile
    if not os.path.isabs(profile_path):
        profile_path = os.path.join(root, profile_path)
    claims_path = args.claims
    if claims_path and not os.path.isabs(claims_path):
        claims_path = os.path.join(root, claims_path)

    scenario_paths: List[str] = []
    observations: List[str] = []
    for observation, relative in DEFAULT_SCENARIOS:
        scenario_dir = args.scenario_dir
        if not os.path.isabs(scenario_dir):
            scenario_dir = os.path.join(root, scenario_dir)
        path = os.path.join(scenario_dir, os.path.basename(relative))
        if not os.path.isfile(path):
            print(
                json.dumps({"error": f"the scenario {path} of the observation {observation} is missing"}),
                file=sys.stderr,
            )
            return 2
        scenario_paths.append(path)
        observations.append(observation)

    try:
        guard_output_destination(stage, evidence_root, run_id, observations)
    except Refusal as refusal:
        print(
            json.dumps(
                {
                    "refused": refusal.code,
                    "reason": refusal.message,
                    "ticket": ticket,
                    "stage": stage,
                    "run_id": run_id,
                    "evidence_root": evidence_root,
                },
                ensure_ascii=False,
                indent=2,
            ),
            file=sys.stderr,
        )
        return 3

    profile = load_profile(profile_path)
    kk_status = read_kk_ticket_status(ticket, root, args.actor or None)
    if not args.session:
        args.session = str(kk_status.get("session") or "")
    started_monotonic = time.monotonic()
    started_utc = utc_now_iso()
    provenance = build_provenance(
        root=root,
        ticket=ticket,
        stage=stage,
        actor=args.actor,
        session=args.session,
        run_id=run_id,
        profile_path=profile_path,
        profile=profile,
        scenario_paths=scenario_paths,
        claims_path=claims_path,
        baseline_actor=args.actor or None,
    )
    provenance["started_utc"] = started_utc

    stage_dir = os.path.join(evidence_root, stage)
    os.makedirs(stage_dir, exist_ok=True)

    scenario_records: List[Dict[str, Any]] = []
    for observation, scenario_path in zip(observations, scenario_paths):
        out_dir = os.path.join(stage_dir, observation)
        os.makedirs(out_dir, exist_ok=True)
        outcome = run_scenario_process(
            root=root,
            profile_path=profile_path,
            scenario_path=scenario_path,
            out_dir=out_dir,
            run_id=run_id,
            ticket=ticket,
            stage=stage,
            actor=args.actor,
            session=args.session,
            claims_path=claims_path,
        )
        summary = outcome["summary"]
        run_dir = str(summary.get("run_dir", ""))
        result_path = os.path.join(run_dir, "result.json") if run_dir else ""
        result: Dict[str, Any] = {}
        if result_path and os.path.isfile(result_path):
            with open(result_path, "r", encoding="utf-8") as handle:
                result = json.load(handle)
        verdict = str(result.get("verdict", "not_run"))
        recheck = recheck_run(run_dir) if run_dir and os.path.isdir(run_dir) else {"ok": False, "mismatches": ["the run produced no directory"]}
        reason_codes = sorted({code for code in (result.get("reason_codes") or []) if code})
        first_failure = ""
        not_run_after_failure = 0
        for arm_entry in (result.get("arms") or {}).values():
            failed = False
            for step in arm_entry.get("steps") or []:
                if step.get("status") == "fail" and not failed:
                    failed = True
                    first_failure = first_failure or str(step.get("step_id"))
                if step.get("status") == "not_run" and failed:
                    not_run_after_failure += 1
        scenario_records.append(
            {
                "observation": observation,
                "scenario_id": result.get("scenario_id"),
                "scenario_path": os.path.relpath(scenario_path, root),
                "scenario_sha256": sha256_file(scenario_path),
                "run_dir": os.path.relpath(run_dir, root) if run_dir else "",
                "verdict": verdict,
                "manifest_sha256": summary.get("manifest_sha256"),
                "reason_codes": reason_codes,
                "first_failure_step": first_failure,
                "not_run_after_failure": not_run_after_failure,
                "runner_exit_code": outcome["exit_code"],
                "recheck_ok": bool(recheck.get("ok")),
                "recheck_verdict": recheck.get("recomputed_verdict"),
                "recheck_mismatches": recheck.get("mismatches", []),
                "stderr": outcome["stderr"].strip()[:2000],
            }
        )
        print(
            f"=== {observation}: verdict={verdict} "
            f"manifest={summary.get('manifest_sha256')} run_dir={run_dir}",
            file=sys.stderr,
        )

    aggregate = aggregate_verdict(scenario_records)
    integrity_problems: List[str] = []
    for record in scenario_records:
        if record["recheck_ok"] is not True:
            integrity_problems.append(
                f"{record['observation']}: the recomputation of the stored attempt does not agree "
                f"with the stored result"
            )
        for mismatch in record["recheck_mismatches"]:
            integrity_problems.append(f"{record['observation']}: {mismatch}")
    if integrity_problems:
        aggregate["aggregate"] = "fail"
        aggregate["reason_codes"] = sorted(
            set(aggregate["reason_codes"]) | {"integrity_recheck_mismatch"}
        )

    ended_monotonic = time.monotonic()
    ended_utc = utc_now_iso()

    record: Dict[str, Any] = {
        "schema_version": SUITE_SCHEMA_VERSION,
        "ticket": ticket,
        "stage": stage,
        "actor": args.actor,
        "session": args.session,
        "run_id": run_id,
        "machine": profile.get("machine"),
        "verdict": aggregate["aggregate"],
        "reason_codes": aggregate["reason_codes"],
        "scenarios": scenario_records,
        "observations": {entry["observation"]: entry["verdict"] for entry in scenario_records},
        "kk_ticket_status": kk_status.get("status"),
        "kk_ticket_status_source": kk_status.get("source"),
        "kk_ticket_status_error": kk_status.get("error", ""),
        "kk_status_is_not_smoke_verdict": True,
        "integrity_problems": integrity_problems,
        "provenance": provenance,
        "started_utc": started_utc,
        "ended_utc": ended_utc,
        "duration_ms": round((ended_monotonic - started_monotonic) * 1000.0, 3),
        "head": git_state(root),
    }

    record_path = os.path.join(stage_dir, f"{run_id}-record.json")
    write_json(record_path, record)

    manifest_files: List[Dict[str, Any]] = []
    for base, dirnames, filenames in os.walk(stage_dir):
        dirnames.sort()
        for name in sorted(filenames):
            absolute = os.path.join(base, name)
            relative = os.path.relpath(absolute, evidence_root).replace(os.sep, "/")
            if relative.endswith(f"{run_id}-manifest.json") or relative.endswith(f"{run_id}-manifest.sha256"):
                continue
            manifest_files.append(
                {
                    "path": relative,
                    "byte_count": os.path.getsize(absolute),
                    "sha256": sha256_file(absolute),
                }
            )
    manifest_files.sort(key=lambda entry: entry["path"])
    manifest = {
        "schema_version": SUITE_SCHEMA_VERSION,
        "ticket": ticket,
        "stage": stage,
        "run_id": run_id,
        "verdict": aggregate["aggregate"],
        "files": manifest_files,
    }
    manifest_path = os.path.join(stage_dir, f"{run_id}-manifest.json")
    write_json(manifest_path, manifest)
    manifest_hash = sha256_file(manifest_path)
    with open(os.path.join(stage_dir, f"{run_id}-manifest.sha256"), "w", encoding="utf-8", newline="") as handle:
        handle.write(f"{manifest_hash}  {run_id}-manifest.json\n")

    summary = {
        "ticket": ticket,
        "stage": stage,
        "run_id": run_id,
        "verdict": aggregate["aggregate"],
        "reason_codes": aggregate["reason_codes"],
        "observations": {entry["observation"]: entry["verdict"] for entry in scenario_records},
        "scenario_manifests": {
            entry["observation"]: entry["manifest_sha256"] for entry in scenario_records
        },
        "run_record": record_path,
        "run_record_sha256": sha256_file(record_path),
        "manifest": manifest_path,
        "manifest_sha256": manifest_hash,
        "kk_ticket_status": kk_status.get("status"),
        "integrity_problems": integrity_problems,
    }
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0 if aggregate["aggregate"] == "pass" else 1


if __name__ == "__main__":
    raise SystemExit(main())
