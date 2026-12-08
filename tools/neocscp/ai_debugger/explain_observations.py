#!/usr/bin/env python3
"""Create a deterministic, read-only AI-debugger explanation.

The input boundary is cscp.debug.observation/v1, never a VM object, host file,
or raw byte buffer. A second observation may be supplied for before/after
comparison; comparison is refused unless both captures belong to the exact
same catalog generation and digest.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys
from typing import Any


SCHEMA = "cscp.debug.observation/v1"
OUTPUT_SCHEMA = "cscp.debug.explanation/v1"
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
FORBIDDEN_KEYS = {
    "vm_pointer", "vm_ptr", "host_file", "host_path", "sidecar_path",
    "raw_bytes", "bytes_base64", "write", "write_request", "breakpoint",
    "instruction_step", "auto_execute",
}
LIFECYCLE_BOUNDARIES = {"reset", "state_load", "state-load", "load_state"}


class Refusal(Exception):
    def __init__(self, code: str, detail: str) -> None:
        super().__init__(detail)
        self.code = code
        self.detail = detail


def load_json(path: pathlib.Path) -> dict[str, Any]:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise Refusal("invalid_observation", f"cannot read observation: {exc}") from exc
    if not isinstance(value, dict):
        raise Refusal("invalid_observation", "observation root must be an object")
    return value


def reject_forbidden(value: Any, path: str = "$") -> None:
    if isinstance(value, dict):
        for key, child in value.items():
            if key in FORBIDDEN_KEYS:
                raise Refusal("forbidden_ai_input", f"{path}.{key} is forbidden")
            if key == "permit_side_effects" and child is True:
                raise Refusal("side_effects_forbidden", "permit_side_effects=true is forbidden")
            reject_forbidden(child, f"{path}.{key}")
    elif isinstance(value, list):
        for index, child in enumerate(value):
            reject_forbidden(child, f"{path}[{index}]")
    elif isinstance(value, str):
        if pathlib.PurePosixPath(value).is_absolute() or pathlib.PureWindowsPath(value).is_absolute():
            raise Refusal("forbidden_ai_input", f"{path} contains an absolute host path")


def require_object(parent: dict[str, Any], key: str) -> dict[str, Any]:
    value = parent.get(key)
    if not isinstance(value, dict):
        raise Refusal("invalid_observation", f"{key} must be an object")
    return value


def validate_observation(obs: dict[str, Any]) -> None:
    reject_forbidden(obs)
    if obs.get("schema", obs.get("format")) != SCHEMA:
        raise Refusal("unsupported_schema", f"expected {SCHEMA}")
    if obs.get("status") not in {"ok", "partial"}:
        raise Refusal("observation_not_explainable", "only ok/partial semantic observations are explainable")
    if not isinstance(obs.get("request_id"), str) or not obs["request_id"]:
        raise Refusal("invalid_observation", "request_id is required")
    capture = require_object(obs, "capture")
    target = require_object(obs, "target")
    raw = require_object(obs, "raw")
    acquisition = require_object(obs, "acquisition")
    if capture.get("source_command") != "catalog.dump":
        raise Refusal("non_authoritative_source", "semantic explanation requires authoritative catalog.dump")
    machine = capture.get("machine")
    if not isinstance(machine, dict) or machine.get("variant") != "x1turbo":
        raise Refusal("wrong_machine", "this debugger profile accepts x1turbo only")
    if not isinstance(capture.get("generation"), int) or capture["generation"] < 0:
        raise Refusal("invalid_observation", "capture generation is required")
    digest = capture.get("catalog_digest")
    if not isinstance(digest, str) or not SHA256_RE.fullmatch(digest):
        raise Refusal("invalid_observation", "canonical catalog digest is required")
    if acquisition.get("code") != "ok":
        raise Refusal("acquisition_failed", "acquisition status is not ok")
    if not all(isinstance(target.get(k), str) and target[k] for k in ("device_key", "kind", "key")):
        raise Refusal("invalid_observation", "device/target identity is incomplete")
    expected_resolved = f"{target['device_key']}.{target['key']}"
    if target.get("resolved_target") != expected_resolved:
        raise Refusal("invalid_observation", "resolved target does not match device/target identity")
    if not isinstance(target.get("descriptor_version"), str) or not target["descriptor_version"]:
        raise Refusal("invalid_observation", "descriptor version is required")
    if target.get("read_effect", "none") != "none":
        raise Refusal("read_has_side_effect", "only read_effect=none targets are accepted")
    sha = raw.get("sha256")
    if not isinstance(sha, str) or not SHA256_RE.fullmatch(sha):
        raise Refusal("invalid_observation", "raw SHA-256 is required")
    ranges = raw.get("valid_ranges")
    if not isinstance(ranges, list):
        raise Refusal("invalid_observation", "valid_ranges must be an array")
    offset = raw.get("offset_bytes")
    logical_length = raw.get("logical_length_bytes")
    byte_count = raw.get("byte_count")
    if not all(isinstance(value, int) and value >= 0
               for value in (offset, logical_length, byte_count)):
        raise Refusal("invalid_observation", "raw offset/length/byte_count are invalid")
    previous_end = 0
    range_bytes = 0
    for item in ranges:
        if not isinstance(item, dict):
            raise Refusal("invalid_observation", "valid range must be an object")
        start, length = item.get("offset"), item.get("length")
        if not isinstance(start, int) or not isinstance(length, int) or start < previous_end or length <= 0:
            raise Refusal("invalid_observation", "valid ranges must be sorted, positive and non-overlapping")
        if start + length > logical_length:
            raise Refusal("invalid_observation", "valid range exceeds logical length")
        previous_end = start + length
        range_bytes += length
    if range_bytes != byte_count:
        raise Refusal("invalid_observation", "valid range byte sum does not match byte_count")
    artifact_ref = raw.get("artifact_ref")
    if artifact_ref is not None:
        if not isinstance(artifact_ref, str):
            raise Refusal("unsafe_artifact_ref", "artifact_ref must be a string or null")
        ref = pathlib.PurePosixPath(artifact_ref)
        if ref.is_absolute() or ".." in ref.parts or "." in ref.parts:
            raise Refusal("unsafe_artifact_ref", "artifact_ref must be artifact-root-relative")
    event = str(capture.get("lifecycle_event", "")).lower()
    if event in LIFECYCLE_BOUNDARIES:
        raise Refusal("lifecycle_boundary", f"capture follows {event}; establish a new baseline")


def identity(obs: dict[str, Any]) -> tuple[str, str, str]:
    target = obs["target"]
    return target["device_key"], target["kind"], target["key"]


def evidence(obs: dict[str, Any], field: dict[str, Any] | None = None) -> dict[str, Any]:
    capture = obs["capture"]
    target = obs["target"]
    raw = obs["raw"]
    out: dict[str, Any] = {
        "request_id": obs["request_id"],
        "source_command": "catalog.dump",
        "machine": {"variant": "x1turbo"},
        "generation": capture["generation"],
        "catalog_digest": capture["catalog_digest"],
        "target": {
            "device_key": target["device_key"], "kind": target["kind"],
            "key": target["key"], "resolved_target": target.get("resolved_target"),
            "descriptor_version": target.get("descriptor_version"),
        },
        "range": {
            "offset_bytes": raw.get("offset_bytes"),
            "logical_length_bytes": raw.get("logical_length_bytes"),
            "valid_ranges": raw["valid_ranges"],
        },
        "raw_sha256": raw["sha256"],
        "artifact_ref": raw.get("artifact_ref"),
    }
    if field is not None:
        out["field"] = {"coordinates": field.get("coords", []), "key": field.get("key")}
    return out


def fields(obs: dict[str, Any]) -> dict[tuple[tuple[Any, ...], str], dict[str, Any]]:
    result: dict[tuple[tuple[Any, ...], str], dict[str, Any]] = {}
    values = obs.get("relevant_fields", [])
    if not isinstance(values, list):
        raise Refusal("invalid_observation", "relevant_fields must be an array")
    for field in values:
        if not isinstance(field, dict) or not isinstance(field.get("coords", []), list):
            raise Refusal("invalid_observation", "field coordinates are invalid")
        if any(not isinstance(coord, (int, str)) for coord in field.get("coords", [])):
            raise Refusal("invalid_observation", "field coordinates must be scalar")
        key = field.get("key")
        if not isinstance(key, str) or not key:
            raise Refusal("invalid_observation", "field key is required")
        result[(tuple(field.get("coords", [])), key)] = field
    return result


def compare(before: dict[str, Any], after: dict[str, Any]) -> list[dict[str, Any]]:
    before_capture = before["capture"]
    after_capture = after["capture"]
    if before_capture["generation"] != after_capture["generation"]:
        raise Refusal("comparison_generation_mismatch", "reset/state-load boundary or stale generation")
    if before_capture["catalog_digest"] != after_capture["catalog_digest"]:
        raise Refusal("comparison_catalog_digest_mismatch", "catalog digests differ")
    if identity(before) != identity(after):
        raise Refusal("comparison_target_mismatch", "device/target identities differ")
    if before["request_id"] == after["request_id"]:
        raise Refusal("comparison_same_request", "before and after request IDs must differ")
    previous = fields(before)
    current = fields(after)
    changes: list[dict[str, Any]] = []
    for field_id in sorted(previous.keys() & current.keys(), key=lambda item: (str(item[0]), item[1])):
        old = previous[field_id]
        new = current[field_id]
        if old.get("raw") == new.get("raw"):
            continue
        changes.append({
            "field": {"coordinates": list(field_id[0]), "key": field_id[1], "meaning": new.get("meaning")},
            "before": {"value": old.get("value"), "formatted": old.get("formatted"), "evidence": evidence(before, old)},
            "after": {"value": new.get("value"), "formatted": new.get("formatted"), "evidence": evidence(after, new)},
        })
    return changes


def make_explanation(after: dict[str, Any], before: dict[str, Any] | None) -> dict[str, Any]:
    changes = compare(before, after) if before is not None else []
    current_fields = fields(after)
    target = after["target"]
    if before is None:
        summary = f"Read {len(current_fields)} decoded field(s) from {target['resolved_target']}."
    else:
        summary = f"Observed {len(changes)} changed field(s) in {target['resolved_target']} within one catalog snapshot."
    reason = ("Re-read the changed target to confirm whether the transition persists."
              if changes else "Re-read the same target to detect the next state transition.")
    return {
        "schema": OUTPUT_SCHEMA,
        "mode": "compare" if before is not None else "read",
        "status": "ok",
        "policy": {
            "read_only": True, "automatic_execution": False,
            "permit_side_effects": False, "raw_bytes_disclosed": False,
            "host_files_disclosed": False, "vm_pointer_disclosed": False,
        },
        "summary": summary,
        "state": [{
            "field": {"coordinates": list(field_id[0]), "key": field_id[1], "meaning": field.get("meaning")},
            "value": field.get("value"), "formatted": field.get("formatted"),
            "evidence": evidence(after, field),
        } for field_id, field in sorted(current_fields.items(), key=lambda item: (str(item[0][0]), item[0][1]))],
        "changes": changes,
        "next_observations": [{
            "execute": False, "command": "catalog.dump",
            "target": {"device_key": target["device_key"], "kind": target["kind"], "key": target["key"]},
            "constraints": {
                "generation": after["capture"]["generation"],
                "catalog_digest": after["capture"]["catalog_digest"],
                "read_effect": "none", "permit_side_effects": False,
            },
            "reason": reason,
        }],
        "evidence_chain": ([evidence(before), evidence(after)] if before is not None
                           else [evidence(after)]),
    }


def refusal_document(exc: Refusal) -> dict[str, Any]:
    return {
        "schema": OUTPUT_SCHEMA, "status": "refused",
        "refusal": {"code": exc.code, "detail": exc.detail},
        "policy": {"read_only": True, "permit_side_effects": False},
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("observation", type=pathlib.Path, help="after/current observation")
    parser.add_argument("--before", type=pathlib.Path, help="previous observation")
    args = parser.parse_args()
    try:
        after = load_json(args.observation)
        validate_observation(after)
        before = load_json(args.before) if args.before else None
        if before is not None:
            validate_observation(before)
        output = make_explanation(after, before)
    except Refusal as exc:
        json.dump(refusal_document(exc), sys.stdout, ensure_ascii=False, indent=2)
        sys.stdout.write("\n")
        return 3
    json.dump(output, sys.stdout, ensure_ascii=False, indent=2)
    sys.stdout.write("\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
