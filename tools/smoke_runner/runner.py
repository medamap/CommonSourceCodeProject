"""Scenario execution, evidence collection and verdict aggregation."""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import time
from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional, Tuple

from . import checks
from .evidence import (
    EventLog,
    build_manifest,
    sha256_file,
    utc_now_iso,
    utc_now_run_id,
    write_json,
    write_manifest,
)
from .protocol import ProtocolError, SpoolClient, build_request, parse_inner_payload
from .scenario import Scenario, Step

RESULT_SCHEMA_VERSION = 1
RUN_RECORD_SCHEMA_VERSION = 1

STEM_PATTERN = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]*$")

PLACEHOLDERS = ("{workspace}", "{run_dir}", "{arm}", "{inbox}", "{outbox}", "{artifact_dir}", "{machine}")


class RunnerError(Exception):
    """Raised when the attempt cannot be started at all."""


@dataclass
class ArmState:
    name: str
    arm_dir: str
    inbox_path: str
    outbox_path: str
    artifact_dir: str
    client: Optional[SpoolClient] = None
    process: Optional[subprocess.Popen] = None
    generation: Optional[int] = None
    step_results: List[Dict[str, Any]] = field(default_factory=list)
    blocked_reason: Optional[str] = None


def _is_profile_v1(profile: Dict[str, Any]) -> bool:
    """Whether this is the accepted profile-v1, file-mailbox launch shape."""
    return isinstance(profile.get("launch"), dict) and isinstance(profile["launch"].get("argv_template"), list)


def _stage_profile_v1_arm(profile: Dict[str, Any], profile_dir: str, arm: ArmState) -> None:
    """Create one isolated profile-v1 runtime without modifying its inputs."""
    home = os.path.join(arm.arm_dir, "home", "CommonSourceCodeProject")
    os.makedirs(home, exist_ok=True)
    for item in profile.get("rom", []) or []:
        source = os.path.join(profile_dir, str(item["path"]))
        target = os.path.join(home, os.path.basename(source))
        shutil.copyfile(source, target)
        if sha256_file(target) != item.get("sha256") or os.path.getsize(target) != item.get("byte_count"):
            raise RunnerError(f"profile ROM binding failed for {item.get('path')}")
    for key in ("config", "media"):
        item = profile.get(key) or {}
        source = os.path.join(profile_dir, str(item.get("path", "")))
        target = os.path.join(arm.arm_dir, os.path.basename(source))
        shutil.copyfile(source, target)
        if sha256_file(target) != item.get("sha256") or os.path.getsize(target) != item.get("byte_count"):
            raise RunnerError(f"profile {key} binding failed")


def _substitute(text: str, values: Dict[str, str]) -> str:
    for key, value in values.items():
        text = text.replace(key, value)
    return text


def _collect_reference_files(
    profile: Dict[str, Any],
    scenario: Scenario,
    scenario_dir: str,
    run_dir: str,
    profile_path: Optional[str] = None,
) -> Tuple[Dict[str, str], List[Dict[str, Any]]]:
    """Copies approved comparison images into the run directory.

    The reference images are bound by the profile (relative to the profile
    directory) and by the scenario (relative to the scenario directory).  The
    copies make the comparison reproducible from the stored run directory
    alone.
    """
    reference_dir = os.path.join(run_dir, "reference")
    os.makedirs(reference_dir, exist_ok=True)
    copied: Dict[str, str] = {}
    records: List[Dict[str, Any]] = []
    sources: List[Tuple[str, Optional[str], str]] = []
    profile_entries = profile.get("references")
    if not profile_entries:
        profile_entries = profile.get("reference")
    for entry in profile_entries or []:
        if isinstance(entry, str):
            sources.append((entry, None, "profile"))
        elif isinstance(entry, dict):
            path = str(entry.get("source") or entry.get("path") or "")
            sources.append((path, entry.get("sha256"), "profile"))
    for step in scenario.steps:
        region = (step.expect or {}).get("region")
        if not isinstance(region, dict):
            continue
        single = region.get("reference")
        if isinstance(single, str) and single:
            sources.append((single, None, "scenario"))
        for item in region.get("references") or []:
            if isinstance(item, str) and item:
                sources.append((item, None, "scenario"))
    profile_dir = os.path.dirname(os.path.abspath(profile_path)) if profile_path else scenario_dir
    for source, expected_hash, base in sources:
        if not source:
            continue
        base_dir = profile_dir if base == "profile" else scenario_dir
        candidate = source if os.path.isabs(source) else os.path.join(base_dir, source)
        if not os.path.isfile(candidate):
            continue
        basename = os.path.basename(candidate)
        target = os.path.join(reference_dir, basename)
        if os.path.abspath(candidate) != os.path.abspath(target):
            shutil.copyfile(candidate, target)
        digest = sha256_file(target)
        if expected_hash and digest != expected_hash:
            raise RunnerError(
                f"reference {basename}: SHA-256 {digest} does not match the approved {expected_hash}"
            )
        copied[basename] = target
        records.append(
            {
                "reference": basename,
                "source": os.path.relpath(candidate, base_dir)
                if not os.path.isabs(source)
                else source,
                "sha256": digest,
                "byte_count": os.path.getsize(target),
            }
        )
    return copied, records


def _launch_command(
    profile: Dict[str, Any], arm: ArmState, workspace: str, run_dir: str, profile_dir: Optional[str] = None
) -> Tuple[List[str], Optional[str], Dict[str, str]]:
    launch = profile.get("launch") or {}
    arm_override = (profile.get("arms") or {}).get(arm.name) if isinstance(profile.get("arms"), dict) else None
    if isinstance(arm_override, dict) and arm_override.get("launch"):
        launch = arm_override["launch"]
    if _is_profile_v1(profile):
        if not profile_dir:
            raise RunnerError("profile-v1 launch requires a profile path")
        values = {
            "{workspace}": workspace, "{run_dir}": run_dir, "{arm}": arm.name,
            "{arm_dir}": arm.arm_dir, "{profile_dir}": profile_dir,
            "{inbox}": arm.inbox_path, "{outbox}": arm.outbox_path,
            "{artifact_dir}": arm.artifact_dir, "{machine}": str(profile.get("machine", "")),
        }
        argv = [_substitute(str(part), values) for part in launch["argv_template"]]
        environment = {
            str(key): _substitute(str(value), values)
            for key, value in (profile.get("environment_template") or {}).items()
        }
        return argv, _substitute(str(launch.get("cwd") or workspace), values), environment
    command = str(launch.get("command", "")).strip()
    args = [str(item) for item in launch.get("args", [])]
    if not command:
        raise RunnerError("profile has no launch command")
    values = {
        "{workspace}": workspace,
        "{run_dir}": run_dir,
        "{arm}": arm.name,
        "{inbox}": arm.inbox_path,
        "{outbox}": arm.outbox_path,
        "{artifact_dir}": arm.artifact_dir,
        "{machine}": str(profile.get("machine", "")),
    }
    argv = [_substitute(command, values)] + [_substitute(item, values) for item in args]
    cwd = launch.get("cwd")
    cwd = _substitute(str(cwd), values) if cwd else workspace
    env = {str(key): _substitute(str(value), values) for key, value in (launch.get("env") or {}).items()}
    return argv, cwd, env


def _arm_verdict(step_results: List[Dict[str, Any]], blocked_reason: Optional[str]) -> str:
    statuses = {row.get("status") for row in step_results}
    if blocked_reason:
        return "blocked"
    if "fail" in statuses:
        return "fail"
    if "not_run" in statuses:
        return "not_run"
    return "pass"


def _observation_verdicts(
    scenario: Scenario, arm_results: Dict[str, List[Dict[str, Any]]], blocked: Dict[str, str]
) -> Dict[str, Any]:
    observations: Dict[str, Any] = {}
    for observation in scenario.observations:
        arms: Dict[str, Any] = {}
        for arm, rows in arm_results.items():
            selected = [row for row in rows if row.get("observation") == observation]
            verdict = "pass"
            reason = ""
            if arm in blocked:
                verdict = "blocked"
                reason = blocked[arm]
            else:
                statuses = [row.get("status") for row in selected]
                if not selected:
                    verdict = "not_applicable"
                    reason = "no step of this observation is declared for this arm"
                elif "fail" in statuses:
                    verdict = "fail"
                    reason = next(
                        (row.get("reason", "") for row in selected if row.get("status") == "fail"),
                        "",
                    )
                elif "not_run" in statuses:
                    verdict = "not_run"
                    reason = next(
                        (row.get("reason", "") for row in selected if row.get("status") == "not_run"),
                        "",
                    )
            arms[arm] = {
                "verdict": verdict,
                "reason": reason,
                "steps": [row.get("step_id") for row in selected],
            }
        arm_verdicts = [entry["verdict"] for entry in arms.values()]
        if "fail" in arm_verdicts:
            overall = "fail"
        elif "blocked" in arm_verdicts:
            overall = "blocked"
        elif "not_run" in arm_verdicts:
            overall = "not_run"
        else:
            overall = "pass"
        observations[observation] = {"verdict": overall, "arms": arms}
    return observations


def _aggregate(observations: Dict[str, Any]) -> str:
    verdicts = [
        entry["verdict"]
        for entry in observations.values()
        if entry["verdict"] != "not_applicable"
    ]
    if not verdicts:
        return "pass"
    if "fail" in verdicts:
        return "fail"
    if "blocked" in verdicts or "not_run" in verdicts:
        return "blocked"
    return "pass"


def run_scenario(
    profile: Dict[str, Any],
    scenario: Scenario,
    out_dir: str,
    *,
    scenario_dir: str,
    workspace: str,
    profile_path: Optional[str] = None,
    run_id: Optional[str] = None,
    provenance: Optional[Dict[str, Any]] = None,
    scenario_document: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    """Runs one scenario and stores the evidence of the attempt."""
    run_id = run_id or utc_now_run_id()
    run_dir = os.path.join(out_dir, run_id)
    if os.path.exists(run_dir):
        raise RunnerError(
            f"run directory {run_dir} already exists: a fixed run id is never overwritten"
        )
    os.makedirs(run_dir, exist_ok=False)

    machine = str(profile.get("machine", scenario.machine))
    events = EventLog(os.path.join(run_dir, "events.jsonl"))
    start = time.monotonic()

    profile_record = dict(profile)
    profile_record.pop("__path__", None)
    if profile_path and os.path.isfile(profile_path):
        profile_record["profile_sha256"] = sha256_file(os.path.abspath(profile_path))
    write_json(os.path.join(run_dir, "profile.json"), profile_record)

    # The scenario document is copied into the run directory so that a later
    # verification can recompute the expectations from the stored evidence
    # without trusting the stored result document.
    scenario_copy = scenario_document if scenario_document is not None else scenario.raw
    write_json(os.path.join(run_dir, "scenario.json"), scenario_copy)

    copied_references, reference_records = _collect_reference_files(
        profile, scenario, scenario_dir, run_dir, profile_path
    )

    arms: Dict[str, ArmState] = {}
    profile_dir = os.path.dirname(os.path.abspath(profile_path)) if profile_path else None
    for arm_name in scenario.arms:
        arm_dir = os.path.join(run_dir, arm_name)
        if _is_profile_v1(profile):
            artifact_dir = os.path.join(arm_dir, "mailbox", "outbox", "artifacts")
            inbox_path = os.path.join(arm_dir, "mailbox", "inbox", "commands.jsonl")
            outbox_path = os.path.join(arm_dir, "mailbox", "outbox", "replies.jsonl")
        else:
            artifact_dir = os.path.join(arm_dir, "artifacts")
            inbox_path = os.path.join(arm_dir, "inbox.jsonl")
            outbox_path = os.path.join(arm_dir, "outbox.jsonl")
        os.makedirs(artifact_dir, exist_ok=True)
        os.makedirs(os.path.dirname(inbox_path), exist_ok=True)
        os.makedirs(os.path.dirname(outbox_path), exist_ok=True)
        for path in (inbox_path, outbox_path):
            if not os.path.exists(path):
                with open(path, "w", encoding="utf-8", newline=""):
                    pass
        arms[arm_name] = ArmState(
            name=arm_name,
            arm_dir=arm_dir,
            inbox_path=inbox_path,
            outbox_path=outbox_path,
            artifact_dir=artifact_dir,
        )
        if _is_profile_v1(profile):
            if not profile_dir:
                raise RunnerError("profile-v1 staging requires a profile path")
            _stage_profile_v1_arm(profile, profile_dir, arms[arm_name])

    arm_results: Dict[str, List[Dict[str, Any]]] = {}
    blocked: Dict[str, str] = {}
    missing_evidence: List[Dict[str, Any]] = []

    for arm_name, arm in arms.items():
        try:
            argv, cwd, extra_env = _launch_command(profile, arm, workspace, run_dir, profile_dir)
        except RunnerError as exc:
            blocked[arm_name] = str(exc)
            arm.blocked_reason = str(exc)
            arm_results[arm_name] = []
            continue
        environment = dict(os.environ)
        environment.update(extra_env)
        stdout_path = os.path.join(arm.arm_dir, "host.stdout.log")
        stderr_path = os.path.join(arm.arm_dir, "host.stderr.log")
        with open(stdout_path, "wb") as stdout_handle, open(stderr_path, "wb") as stderr_handle:
            try:
                arm.process = subprocess.Popen(
                    argv,
                    cwd=cwd,
                    env=environment,
                    stdout=stdout_handle,
                    stderr=stderr_handle,
                )
            except OSError as exc:
                blocked[arm_name] = f"launch failed: {exc}"
                arm.blocked_reason = blocked[arm_name]
                arm_results[arm_name] = []
                continue
        events.record(
            "launch",
            arm=arm_name,
            elapsed_ms=(time.monotonic() - start) * 1000.0,
            detail={"argv": argv, "cwd": cwd},
        )

        client = SpoolClient(arm.inbox_path, arm.outbox_path)
        arm.client = client

        first_step = True
        request_counter = 0
        for step in scenario.steps_for(arm_name):
            if first_step:
                first_step = False
            request_counter += 1
            stem = step.request_stem(arm_name, request_counter)
            previous_failed = any(row.get("status") in ("fail", "blocked") for row in arm.step_results)
            if previous_failed:
                arm.step_results.append(
                    {
                        "step_id": step.step_id,
                        "observation": step.observation,
                        "command": step.command,
                        "status": "not_run",
                        "reason": "a previous step of this arm failed",
                        "checks": [],
                        "measured": {},
                        "evidence": [],
                    }
                )
                continue

            request_id = stem
            if step.delay_s:
                time.sleep(step.delay_s)
            payload = step.resolved_payload(arm_name, stem)
            payload = _substitute(payload, {"{arm_dir}": arm.arm_dir, "{run_dir}": run_dir})
            generation = arm.generation if arm.generation is not None else 0
            request = build_request(
                request_id, step.command, payload, generation=generation, sequence=0, frame_index=0
            )
            try:
                client.send(request)
            except OSError as exc:
                arm.step_results.append(
                    {
                        "step_id": step.step_id,
                        "observation": step.observation,
                        "command": step.command,
                        "request_id": request_id,
                        "status": "fail",
                        "reason": f"request could not be written: {exc}",
                        "reason_code": "inbox_write_failed",
                        "checks": [],
                        "measured": {},
                        "evidence": [],
                    }
                )
                continue
            events.record(
                "request_sent",
                arm=arm_name,
                request_id=request_id,
                command=step.command,
                generation=generation,
                elapsed_ms=(time.monotonic() - start) * 1000.0,
            )

            reply = client.wait_for_reply(request_id, step.command, timeout_s=step.timeout_s)
            if reply is None:
                reason_code = "launch_path_unreachable" if step.operation == "ping" else "reply_timeout"
                status = "blocked" if reason_code == "launch_path_unreachable" else "fail"
                arm.step_results.append(
                    {
                        "step_id": step.step_id,
                        "observation": step.observation,
                        "command": step.command,
                        "request_id": request_id,
                        "status": status,
                        "reason": f"no correlated reply within {step.timeout_s} s",
                        "reason_code": reason_code,
                        "checks": [],
                        "measured": {},
                        "evidence": [],
                    }
                )
                events.record(
                    "reply_timeout",
                    arm=arm_name,
                    request_id=request_id,
                    command=step.command,
                    elapsed_ms=(time.monotonic() - start) * 1000.0,
                )
                if status == "blocked":
                    blocked[arm_name] = "no reply to the initial cp.ping: the public launch path is not connected"
                continue

            events.record(
                "reply_received",
                arm=arm_name,
                request_id=request_id,
                command=step.command,
                sequence=reply.get("sequence"),
                frame_index=reply.get("frame_index"),
                generation=reply.get("generation"),
                elapsed_ms=(time.monotonic() - start) * 1000.0,
            )

            inner: Optional[Dict[str, Any]] = None
            try:
                inner = parse_inner_payload(reply)
            except ProtocolError as exc:
                inner = None
                arm.step_results.append(
                    {
                        "step_id": step.step_id,
                        "observation": step.observation,
                        "command": step.command,
                        "request_id": request_id,
                        "status": "fail",
                        "reason": str(exc),
                        "reason_code": "invalid_reply_payload",
                        "checks": [],
                        "measured": {},
                        "evidence": [],
                    }
                )
                continue

            if step.command == "cp.ping" and reply.get("status") == "ok":
                value = reply.get("generation")
                if isinstance(value, int):
                    arm.generation = value
            elif step.command == "control.reset" and reply.get("status") == "ok":
                # Profile v1 follows the accepted reset handshake: the next
                # ping is deliberately generation zero and establishes the
                # post-reset generation from its reply.
                arm.generation = 0

            artifact_stem = step.artifact_stem or stem
            if step.artifact_kind != "none" and not STEM_PATTERN.match(artifact_stem):
                arm.step_results.append(
                    {
                        "step_id": step.step_id,
                        "observation": step.observation,
                        "command": step.command,
                        "request_id": request_id,
                        "status": "fail",
                        "reason": f"artifact stem {artifact_stem!r} is not a single basename",
                        "reason_code": "artifact_path_rejected",
                        "checks": [],
                        "measured": {},
                        "evidence": [],
                    }
                )
                continue
            evidence_paths: List[str] = []
            if step.artifact_kind != "none":
                suffix = ".bin" if step.artifact_kind == "bin" else ".png"
                artifact_path = os.path.join(arm.artifact_dir, artifact_stem + suffix)
                if not client.await_artifact(artifact_path):
                    missing_evidence.append(
                        {"arm": arm_name, "step": step.step_id, "path": os.path.relpath(artifact_path, run_dir)}
                    )
                else:
                    evidence_paths.append(os.path.relpath(artifact_path, run_dir))
                    sidecar = artifact_path.rsplit(".", 1)[0] + ".json"
                    if os.path.isfile(sidecar):
                        evidence_paths.append(os.path.relpath(sidecar, run_dir))

            step_checks, measured = checks.evaluate(
                expect=step.expect,
                reply=reply,
                inner=inner,
                artifact_dir=arm.artifact_dir,
                artifact_stem=artifact_stem,
                artifact_kind=step.artifact_kind,
                current_generation=arm.generation,
                reference_dir=os.path.join(run_dir, "reference"),
                scenario_dir=scenario_dir,
            )
            failed = [check for check in step_checks if not check.ok]
            status = "pass" if not failed else "fail"
            reason = "" if not failed else failed[0].reason or f"check {failed[0].name} failed"
            row = {
                "step_id": step.step_id,
                "observation": step.observation,
                "operation": step.operation,
                "command": step.command,
                "request_id": request_id,
                "status": status,
                "reason": reason,
                "reason_code": "" if not failed else failed[0].name,
                "checks": [check.to_dict() for check in step_checks],
                "measured": measured,
                "evidence": evidence_paths,
            }
            arm.step_results.append(row)
            events.record(
                "judged",
                arm=arm_name,
                request_id=request_id,
                command=step.command,
                sequence=reply.get("sequence"),
                frame_index=reply.get("frame_index"),
                elapsed_ms=(time.monotonic() - start) * 1000.0,
                detail={"status": status, "reason": reason},
            )
        arm_results[arm_name] = arm.step_results

    for arm in arms.values():
        if arm.process is not None:
            try:
                arm.process.terminate()
                arm.process.wait(timeout=10)
            except (OSError, subprocess.TimeoutExpired):
                try:
                    arm.process.kill()
                except OSError:
                    pass
        if _is_profile_v1(profile):
            # The raw public spool is authoritative.  Archive byte-identical
            # copies only after the host has closed, as profile v1 specifies.
            for source, name in ((arm.inbox_path, "inbox.jsonl"), (arm.outbox_path, "outbox.jsonl")):
                if os.path.isfile(source):
                    shutil.copyfile(source, os.path.join(arm.arm_dir, name))
            if os.path.isdir(arm.artifact_dir):
                shutil.copytree(arm.artifact_dir, os.path.join(arm.arm_dir, "artifacts"))
        if arm.client is not None:
            for violation in arm.client.audit.violations:
                events.record(
                    "contract_violation",
                    arm=arm.name,
                    elapsed_ms=(time.monotonic() - start) * 1000.0,
                    detail={"detail": violation},
                )

    observations = _observation_verdicts(scenario, arm_results, blocked)
    verdict = _aggregate(observations)

    pre_manifest = build_manifest(run_dir, run_id, machine)
    manifest_entries = {entry["path"]: entry for entry in pre_manifest["files"]}
    consistency: List[Dict[str, Any]] = []
    for arm_name, rows in arm_results.items():
        for row in rows:
            for relative in row.get("evidence", []):
                if not relative.endswith((".bin", ".png")):
                    continue
                entry = manifest_entries.get(relative)
                measured_hash = row.get("measured", {}).get("artifact_sha256")
                matches = bool(entry) and (
                    measured_hash is None or entry["sha256"] == measured_hash
                )
                consistency.append(
                    {
                        "arm": arm_name,
                        "step": row.get("step_id"),
                        "path": relative,
                        "manifest_sha256": entry["sha256"] if entry else None,
                        "measured_sha256": measured_hash,
                        "matches": matches,
                    }
                )

    result = {
        "schema_version": RESULT_SCHEMA_VERSION,
        "run_id": run_id,
        "machine": machine,
        "scenario_id": scenario.scenario_id,
        "verdict": verdict,
        "observations": observations,
        "arms": {
            name: {
                "verdict": _arm_verdict(rows, blocked.get(name)),
                "blocked_reason": blocked.get(name, ""),
                "steps": rows,
            }
            for name, rows in arm_results.items()
        },
        "references": reference_records,
        "missing_evidence": missing_evidence,
        "evidence_consistency": consistency,
        "reason_codes": sorted(
            {row.get("reason_code", "") for rows in arm_results.values() for row in rows if row.get("reason_code")}
        ),
    }
    write_json(os.path.join(run_dir, "result.json"), result)

    record: Dict[str, Any] = {
        "schema_version": RUN_RECORD_SCHEMA_VERSION,
        "ticket": (provenance or {}).get("ticket", ""),
        "stage": (provenance or {}).get("stage", ""),
        "actor": (provenance or {}).get("actor", ""),
        "session": (provenance or {}).get("session", ""),
        "run_id": run_id,
        "machine": machine,
        "scenario_id": scenario.scenario_id,
        "verdict": verdict,
        "reason_codes": result["reason_codes"],
        "observations": {name: entry["verdict"] for name, entry in observations.items()},
        "started_utc": (provenance or {}).get("started_utc"),
        "ended_utc": utc_now_iso(),
    }
    if provenance:
        record["provenance"] = provenance
    write_json(os.path.join(run_dir, "run_record.json"), record)

    manifest = build_manifest(run_dir, run_id, machine)
    manifest_hash = write_manifest(run_dir, manifest)

    return {
        "run_dir": run_dir,
        "run_id": run_id,
        "verdict": verdict,
        "result": result,
        "manifest_sha256": manifest_hash,
        "run_record": record,
    }
