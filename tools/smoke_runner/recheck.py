"""Independent recomputation of a stored attempt (design sections 3 and 5).

The stored ``result.json`` is never trusted.  The verdicts are recomputed
from the raw evidence of the run:

* the archived request spool (``inbox.jsonl``) and the archived reply spool
  (``outbox.jsonl``) are correlated again by ``request_id`` and ``command``,
  the reply sequence must strictly increase and the frame index must not
  decrease,
* every expectation of the scenario is evaluated again against the archived
  reply payload and the archived artifacts (byte count, SHA-256, memory
  bytes, PNG decode and pixel comparison),
* the observation verdicts and the aggregate verdict are recomputed from
  those results and compared with the stored ones.

Every difference is reported; a difference is an evidence integrity failure.
"""

from __future__ import annotations

import json
import os
from typing import Any, Dict, List, Optional, Tuple

from . import checks
from .evidence import sha256_file, verify_manifest
from .protocol import ProtocolError, parse_inner_payload
from .scenario import ScenarioError, load_scenario


class RecheckError(Exception):
    """Raised when a stored attempt cannot be recomputed at all."""


def _read_jsonl(path: str) -> List[Dict[str, Any]]:
    rows: List[Dict[str, Any]] = []
    if not os.path.isfile(path):
        return rows
    with open(path, "r", encoding="utf-8") as handle:
        for number, line in enumerate(handle.read().splitlines(), start=1):
            text = line.strip()
            if not text:
                continue
            try:
                value = json.loads(text)
            except json.JSONDecodeError:
                rows.append({"__parse_error__": f"line {number} is not JSON"})
                continue
            if isinstance(value, dict):
                rows.append(value)
    return rows


def _arm_paths(run_dir: str, arm: str) -> Dict[str, str]:
    arm_dir = os.path.join(run_dir, arm)
    return {
        "arm_dir": arm_dir,
        "inbox": os.path.join(arm_dir, "inbox.jsonl"),
        "outbox": os.path.join(arm_dir, "outbox.jsonl"),
        "artifacts": os.path.join(arm_dir, "artifacts"),
    }


def _correlate(
    arm: str, requests: List[Dict[str, Any]], replies: List[Dict[str, Any]]
) -> Tuple[Dict[str, Dict[str, Any]], List[str], int]:
    """Correlates the archived spools again and returns the reply map."""
    problems: List[str] = []
    reply_map: Dict[str, Dict[str, Any]] = {}
    request_ids = {str(request.get("request_id")) for request in requests if "__parse_error__" not in request}
    last_sequence = 0
    last_frame = 0
    seen: List[str] = []
    notifications = 0
    for reply in replies:
        if "__parse_error__" in reply:
            problems.append(f"{arm}: reply spool: {reply['__parse_error__']}")
            continue
        request_id = str(reply.get("request_id"))
        if request_id not in request_ids:
            # A host notification that does not correlate to a request of this
            # run is not part of the reply series and is not audited here.
            notifications += 1
            continue
        if reply.get("is_reply") is not True:
            problems.append(f"{arm}: {request_id}: is_reply is not true")
        if request_id in seen:
            problems.append(f"{arm}: {request_id}: duplicate reply correlation")
        seen.append(request_id)
        sequence = reply.get("sequence")
        if not isinstance(sequence, int) or sequence <= 0:
            problems.append(f"{arm}: {request_id}: reply sequence is not positive")
        elif sequence <= last_sequence:
            problems.append(f"{arm}: {request_id}: reply sequence does not increase")
        else:
            last_sequence = sequence
        frame_index = reply.get("frame_index")
        if not isinstance(frame_index, int):
            problems.append(f"{arm}: {request_id}: reply frame_index is not an integer")
        elif frame_index < last_frame:
            problems.append(f"{arm}: {request_id}: reply frame_index decreased")
        else:
            last_frame = frame_index
        reply_map.setdefault(request_id, reply)
    for request in requests:
        if "__parse_error__" in request:
            problems.append(f"{arm}: request spool: {request['__parse_error__']}")
            continue
        request_id = str(request.get("request_id"))
        reply = reply_map.get(request_id)
        if reply is None:
            problems.append(f"{arm}: {request_id}: no correlated reply in the archived spool")
            continue
        if reply.get("command") != request.get("command"):
            problems.append(
                f"{arm}: {request_id}: reply command {reply.get('command')!r} "
                f"does not match the request command {request.get('command')!r}"
            )
    return reply_map, problems, notifications


def _recompute_steps(
    arm: str,
    stored_rows: List[Dict[str, Any]],
    reply_map: Dict[str, Dict[str, Any]],
    artifact_dir: str,
    reference_dir: str,
    scenario_dir: str,
) -> Tuple[List[Dict[str, Any]], List[str]]:
    """Re-evaluates every recorded step from the archived evidence."""
    problems: List[str] = []
    rows: List[Dict[str, Any]] = []
    generation: Optional[int] = None
    for stored in stored_rows:
        row: Dict[str, Any] = {
            "step_id": stored.get("step_id"),
            "observation": stored.get("observation"),
            "command": stored.get("command"),
            "request_id": stored.get("request_id"),
            "stored_status": stored.get("status"),
            "stored_reason_code": stored.get("reason_code", ""),
        }
        stored_status = str(stored.get("status"))
        request_id = stored.get("request_id")
        if stored_status in ("fail", "blocked") and not request_id:
            row["recomputed_status"] = stored_status
            row["matches"] = True
            rows.append(row)
            continue
        if stored_status == "not_run":
            row["recomputed_status"] = "not_run"
            row["matches"] = True
            rows.append(row)
            continue
        reply = reply_map.get(str(request_id)) if request_id else None
        if reply is None:
            problems.append(
                f"{arm}: step {stored.get('step_id')}: the archived spool has no reply "
                f"for request {request_id!r}"
            )
            row["recomputed_status"] = "fail"
            row["matches"] = False
            rows.append(row)
            continue
        inner: Optional[Dict[str, Any]] = None
        try:
            inner = parse_inner_payload(reply)
        except ProtocolError as exc:
            problems.append(f"{arm}: step {stored.get('step_id')}: {exc}")
        if reply.get("command") == "cp.ping" and reply.get("status") == "ok":
            value = reply.get("generation")
            if isinstance(value, int):
                generation = value
        elif reply.get("command") == "control.reset" and reply.get("status") == "ok":
            generation = 0
        expect = stored.get("expect") or {}
        step_checks, measured = checks.evaluate(
            expect=expect,
            reply=reply,
            inner=inner,
            artifact_dir=artifact_dir,
            artifact_stem=stored.get("artifact_stem"),
            artifact_kind=stored.get("artifact_kind", "none"),
            current_generation=generation,
            reference_dir=reference_dir,
            scenario_dir=scenario_dir,
        )
        failed = [check for check in step_checks if not check.ok]
        recomputed = "pass" if not failed else "fail"
        row["recomputed_status"] = recomputed
        row["recomputed_reason"] = failed[0].reason if failed else ""
        row["recomputed_checks"] = [check.to_dict() for check in step_checks]
        row["recomputed_measured"] = measured
        row["matches"] = recomputed == stored_status
        if not row["matches"]:
            problems.append(
                f"{arm}: step {stored.get('step_id')}: recomputed status {recomputed!r} "
                f"differs from the stored status {stored_status!r}"
            )
        rows.append(row)
    return rows, problems


def _artifact_bindings(
    run_dir: str, manifest: Dict[str, Any], stored_rows: List[Dict[str, Any]]
) -> List[Dict[str, Any]]:
    """Re-binds every artifact to the manifest and to its sidecar."""
    entries = {entry["path"]: entry for entry in manifest.get("files", [])}
    rows: List[Dict[str, Any]] = []
    for stored in stored_rows:
        for relative in stored.get("evidence") or []:
            if not relative.endswith((".bin", ".png")):
                continue
            absolute = os.path.join(run_dir, relative)
            entry = entries.get(relative)
            digest = sha256_file(absolute) if os.path.isfile(absolute) else None
            sidecar_path = absolute.rsplit(".", 1)[0] + ".json"
            sidecar_sha = None
            sidecar_count = None
            if os.path.isfile(sidecar_path):
                try:
                    with open(sidecar_path, "r", encoding="utf-8") as handle:
                        sidecar = json.load(handle)
                    sidecar_sha = sidecar.get("sha256")
                    sidecar_count = sidecar.get("byte_count")
                except (OSError, ValueError):
                    sidecar_sha = None
            rows.append(
                {
                    "path": relative,
                    "file_sha256": digest,
                    "manifest_sha256": entry.get("sha256") if entry else None,
                    "matches_manifest": bool(entry) and entry.get("sha256") == digest,
                    "sidecar_sha256": sidecar_sha,
                    "sidecar_byte_count": sidecar_count,
                    "sidecar_matches": sidecar_sha == digest,
                }
            )
    return rows


def recheck_run(run_dir: str) -> Dict[str, Any]:
    """Recomputes the verdicts of a stored attempt from its raw evidence."""
    run_dir = os.path.abspath(run_dir)
    summary: Dict[str, Any] = {"run_dir": run_dir, "mismatches": [], "reason_codes": []}
    result_path = os.path.join(run_dir, "result.json")
    scenario_path = os.path.join(run_dir, "scenario.json")
    if not os.path.isfile(result_path):
        summary["ok"] = False
        summary["stored_verdict"] = "missing_result"
        summary["recomputed_verdict"] = "missing_result"
        summary["mismatches"].append("result.json is missing")
        return summary
    if not os.path.isfile(scenario_path):
        summary["ok"] = False
        summary["stored_verdict"] = None
        summary["recomputed_verdict"] = "not_recomputable"
        summary["mismatches"].append(
            "scenario.json is missing: the expectations cannot be recomputed"
        )
        return summary
    with open(result_path, "r", encoding="utf-8") as handle:
        stored_result = json.load(handle)
    try:
        scenario = load_scenario(scenario_path)
    except ScenarioError as exc:
        summary["ok"] = False
        summary["mismatches"].append(f"scenario.json is unusable: {exc}")
        return summary

    summary["stored_verdict"] = stored_result.get("verdict")
    summary["scenario_id"] = stored_result.get("scenario_id")
    summary["scenario_sha256"] = sha256_file(scenario_path)
    manifest_state = verify_manifest(run_dir)
    summary["manifest"] = manifest_state
    manifest_document: Dict[str, Any] = {"files": []}
    manifest_path = os.path.join(run_dir, "manifest.json")
    if os.path.isfile(manifest_path):
        try:
            with open(manifest_path, "r", encoding="utf-8") as handle:
                manifest_document = json.load(handle)
        except (OSError, ValueError):
            manifest_document = {"files": []}
    if not manifest_state.get("ok"):
        for reason in manifest_state.get("mismatches", []):
            summary["mismatches"].append(f"manifest: {reason}")

    reference_dir = os.path.join(run_dir, "reference")
    problems: List[str] = []
    recomputed_arms: Dict[str, Any] = {}
    artifact_rows: List[Dict[str, Any]] = []

    stored_arms = stored_result.get("arms") or {}
    for arm in scenario.arms:
        paths = _arm_paths(run_dir, arm)
        if arm not in stored_arms:
            problems.append(f"{arm}: the stored result has no arm of this name")
            continue
        requests = _read_jsonl(paths["inbox"])
        replies = _read_jsonl(paths["outbox"])
        reply_map, correlation_problems, notifications = _correlate(arm, requests, replies)
        problems.extend(correlation_problems)
        stored_rows: List[Dict[str, Any]] = []
        used: set = set()
        for step in scenario.steps_for(arm):
            for stored in (stored_arms[arm].get("steps") or []):
                if stored.get("step_id") == step.step_id and id(stored) not in used:
                    used.add(id(stored))
                    stored_rows.append(stored)
        for stored in stored_rows:
            stored["expect"] = step_expect(scenario, stored.get("step_id"))
            stem = artifact_stem_of(stored)
            stored["artifact_stem"] = stem
            stored["artifact_kind"] = artifact_kind_of(stored, scenario, stored.get("step_id"))
        rows, step_problems = _recompute_steps(
            arm,
            stored_rows,
            reply_map,
            paths["artifacts"],
            reference_dir,
            os.path.dirname(scenario_path),
        )
        problems.extend(step_problems)
        artifact_rows.extend(_artifact_bindings(run_dir, manifest_document, stored_rows))
        recomputed_arms[arm] = {
            "request_count": len(requests),
            "reply_count": len(replies),
            "uncorrelated_notifications": notifications,
            "steps": rows,
        }

    for row in artifact_rows:
        if not row["matches_manifest"]:
            problems.append(f"artifact {row['path']}: the file hash differs from the manifest")
        if not row["sidecar_matches"]:
            problems.append(f"artifact {row['path']}: the sidecar does not bind the artifact bytes")

    observations: Dict[str, Any] = {}
    for observation in scenario.observations:
        verdicts = []
        for arm in scenario.arms:
            arm_entry = (stored_result.get("observations") or {}).get(observation, {}).get("arms", {})
            arm_verdict = (arm_entry.get(arm) or {}).get("verdict")
            recomputed = "pass"
            for row in recomputed_arms.get(arm, {}).get("steps", []):
                if row.get("observation") != observation:
                    continue
                status = row.get("recomputed_status")
                if status == "fail":
                    recomputed = "fail"
                    break
                if status in ("blocked", "not_run") and recomputed == "pass":
                    recomputed = status
            if arm_verdict != recomputed:
                problems.append(
                    f"observation {observation} / arm {arm}: recomputed {recomputed!r} "
                    f"differs from the stored {arm_verdict!r}"
                )
            verdicts.append(recomputed)
        if "fail" in verdicts:
            overall = "fail"
        elif "blocked" in verdicts:
            overall = "blocked"
        elif "not_run" in verdicts:
            overall = "blocked"
        else:
            overall = "pass"
        observations[observation] = overall

    verdicts = list(observations.values())
    if "fail" in verdicts:
        recomputed_verdict = "fail"
    elif "blocked" in verdicts:
        recomputed_verdict = "blocked"
    elif "not_run" in verdicts:
        recomputed_verdict = "blocked"
    else:
        recomputed_verdict = "pass"

    summary["observations"] = observations
    summary["recomputed_verdict"] = recomputed_verdict
    summary["verdict_matches"] = recomputed_verdict == stored_result.get("verdict")
    summary["arms"] = recomputed_arms
    summary["artifacts"] = artifact_rows
    if not summary["verdict_matches"]:
        problems.append(
            f"aggregate verdict: recomputed {recomputed_verdict!r} differs from the stored "
            f"{stored_result.get('verdict')!r}"
        )
    summary["mismatches"].extend(problems)
    summary["reason_codes"] = sorted(
        {
            str(row.get("stored_reason_code"))
            for arm in recomputed_arms.values()
            for row in arm.get("steps", [])
            if row.get("stored_reason_code")
        }
    )
    summary["ok"] = not summary["mismatches"] and recomputed_verdict == "pass"
    return summary


def step_expect(scenario, step_id: Optional[str]) -> Dict[str, Any]:
    """Returns the expectation of a step of the scenario."""
    for step in scenario.steps:
        if step.step_id == step_id:
            return step.expect
    return {}


def artifact_stem_of(stored: Dict[str, Any]) -> Optional[str]:
    """Returns the artifact stem of a stored step from its own evidence path."""
    for relative in stored.get("evidence") or []:
        name = os.path.basename(str(relative))
        if name.endswith(".png") or name.endswith(".bin"):
            return name.rsplit(".", 1)[0]
    return None


def artifact_kind_of(stored: Dict[str, Any], scenario, step_id: Optional[str]) -> str:
    """Returns the artifact kind of a step: the archived evidence decides it."""
    for relative in stored.get("evidence") or []:
        name = os.path.basename(str(relative))
        if name.endswith(".png"):
            return "png"
        if name.endswith(".bin"):
            return "bin"
    for step in scenario.steps:
        if step.step_id == step_id:
            return step.artifact_kind
    return "none"
