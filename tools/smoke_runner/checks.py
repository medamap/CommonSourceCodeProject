"""Expectation checks of one executed step."""

from __future__ import annotations

import hashlib
import json
import os
from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional, Tuple

from .png import DecodedImage, PngError, compare_regions, decode_png_file


@dataclass
class Check:
    name: str
    ok: bool
    expected: Any = None
    actual: Any = None
    reason: str = ""

    def to_dict(self) -> Dict[str, Any]:
        row: Dict[str, Any] = {"name": self.name, "ok": self.ok}
        if self.expected is not None:
            row["expected"] = self.expected
        if self.actual is not None:
            row["actual"] = self.actual
        if self.reason:
            row["reason"] = self.reason
        return row


def lookup(document: Any, path: str) -> Tuple[bool, Any]:
    """Looks up a dotted path inside a decoded JSON document."""
    current = document
    for part in path.split("."):
        if isinstance(current, dict) and part in current:
            current = current[part]
            continue
        if isinstance(current, list) and part.isdigit() and int(part) < len(current):
            current = current[int(part)]
            continue
        return False, None
    return True, current


def _check_field(name: str, path: str, expected: Any, inner: Dict[str, Any]) -> Check:
    found, actual = lookup(inner, path)
    if not found:
        return Check(name, False, expected, None, f"field {path!r} is absent")
    if actual != expected:
        return Check(name, False, expected, actual, f"field {path!r} differs")
    return Check(name, True, expected, actual)


def evaluate(
    *,
    expect: Dict[str, Any],
    reply: Optional[Dict[str, Any]],
    inner: Optional[Dict[str, Any]],
    artifact_dir: Optional[str],
    artifact_stem: Optional[str],
    artifact_kind: str,
    current_generation: Optional[int],
    reference_dir: Optional[str],
    scenario_dir: Optional[str],
) -> Tuple[List[Check], Dict[str, Any]]:
    """Evaluates the expectations of one step.

    Returns the check list and a measured-value mapping that is stored in the
    result document.
    """
    checks: List[Check] = []
    measured: Dict[str, Any] = {}

    if reply is None:
        checks.append(Check("reply_received", False, None, None, "no correlated reply"))
        return checks, measured
    checks.append(Check("reply_received", True, True, True))

    outer_status = expect.get("outer_status", "ok")
    checks.append(
        Check("outer_status", reply.get("status") == outer_status, outer_status, reply.get("status"))
    )

    if inner is not None:
        inner_status = expect.get("inner_status", "ok")
        if "status" in inner:
            checks.append(
                Check("inner_status", inner.get("status") == inner_status, inner_status, inner.get("status"))
            )
        else:
            checks.append(
                Check("inner_status", True, inner_status, None, "inner payload carries no status field")
            )
    elif "inner_status" in expect:
        checks.append(Check("inner_status", False, expect["inner_status"], None, "no inner payload"))

    generation_rule = expect.get("generation", "any")
    reply_generation = reply.get("generation")
    if generation_rule == "nonzero":
        checks.append(
            Check(
                "generation",
                isinstance(reply_generation, int) and reply_generation > 0,
                "nonzero",
                reply_generation,
            )
        )
    elif generation_rule != "any":
        checks.append(Check("generation", reply_generation == generation_rule, generation_rule, reply_generation))
    if expect.get("inner_generation_matches") and inner is not None:
        inner_generation = inner.get("generation")
        measured["inner_generation"] = inner_generation
        checks.append(
            Check(
                "inner_generation_matches",
                current_generation is not None and inner_generation == current_generation,
                current_generation,
                inner_generation,
            )
        )

    for path, expected_value in (expect.get("fields") or {}).items():
        if inner is None:
            checks.append(Check(f"field:{path}", False, expected_value, None, "no inner payload"))
            continue
        checks.append(_check_field(f"field:{path}", path, expected_value, inner))
    for path in (expect.get("field_presence") or []):
        if inner is None:
            checks.append(Check(f"presence:{path}", False, True, None, "no inner payload"))
            continue
        found, _ = lookup(inner, path)
        checks.append(Check(f"presence:{path}", found, True, found))

    artifact_expect = expect.get("artifact") or {}
    artifact_path = None
    if artifact_kind != "none" and artifact_stem:
        suffix = ".bin" if artifact_kind == "bin" else ".png"
        candidate = os.path.join(artifact_dir or "", artifact_stem + suffix)
        artifact_path = candidate
        if os.path.islink(candidate):
            checks.append(
                Check("artifact_present", False, "regular file", "symlink", "artifact is a symbolic link")
            )
        elif artifact_dir:
            base = os.path.realpath(artifact_dir)
            resolved = os.path.realpath(candidate)
            if not resolved.startswith(base + os.sep):
                checks.append(
                    Check(
                        "artifact_present",
                        False,
                        "inside the artifact directory",
                        resolved,
                        "artifact path leaves the artifact directory",
                    )
                )
        exists = os.path.isfile(candidate) and not os.path.islink(candidate)
        checks.append(Check("artifact_present", exists, candidate, exists, "artifact file is missing"))
        if exists:
            with open(candidate, "rb") as handle:
                data = handle.read()
            digest = hashlib.sha256(data).hexdigest()
            measured["artifact_sha256"] = digest
            measured["artifact_byte_count"] = len(data)
            if "sha256" in artifact_expect:
                checks.append(
                    Check("artifact_sha256", digest == artifact_expect["sha256"], artifact_expect["sha256"], digest)
                )
            if "byte_count" in artifact_expect:
                checks.append(
                    Check(
                        "artifact_byte_count",
                        len(data) == artifact_expect["byte_count"],
                        artifact_expect["byte_count"],
                        len(data),
                    )
                )
            if artifact_kind == "bin" and "hex" in artifact_expect:
                actual_hex = data.hex()
                checks.append(
                    Check("artifact_hex", actual_hex == artifact_expect["hex"], artifact_expect["hex"], actual_hex)
                )
            sidecar_path = os.path.join(artifact_dir or "", artifact_stem + ".json")
            if os.path.isfile(sidecar_path):
                with open(sidecar_path, "r", encoding="utf-8") as handle:
                    sidecar = json.load(handle)
                measured["sidecar_path"] = sidecar_path
                if "sha256" in sidecar:
                    checks.append(
                        Check("sidecar_sha256", sidecar["sha256"] == digest, digest, sidecar.get("sha256"))
                    )
                if "byte_count" in sidecar:
                    checks.append(
                        Check(
                            "sidecar_byte_count",
                            sidecar["byte_count"] == len(data),
                            len(data),
                            sidecar.get("byte_count"),
                        )
                    )
                for path, expected_value in (artifact_expect.get("sidecar_fields") or {}).items():
                    found, actual = lookup(sidecar, path)
                    ok = found and actual == expected_value
                    checks.append(
                        Check(
                            f"sidecar:{path}",
                            ok,
                            expected_value,
                            actual if found else None,
                            "" if found else f"sidecar field {path!r} is absent",
                        )
                    )
            elif "sidecar_fields" in artifact_expect:
                checks.append(Check("sidecar_present", False, "present", "missing", "sidecar is missing"))

    if artifact_kind != "none" and artifact_path and inner is not None:
        data_ref = inner.get("data_ref")
        if isinstance(data_ref, dict):
            basename = os.path.basename(str(data_ref.get("path", "")))
            expected_basename = os.path.basename(artifact_path)
            checks.append(
                Check("data_ref_basename", basename == expected_basename, expected_basename, basename)
            )
            if data_ref.get("sha256") is not None:
                checks.append(
                    Check(
                        "data_ref_sha256",
                        data_ref.get("sha256") == measured.get("artifact_sha256"),
                        measured.get("artifact_sha256"),
                        data_ref.get("sha256"),
                    )
                )

    region = expect.get("region")
    if region:
        references = region.get("references") or [region.get("reference", "")]
        rect = tuple(int(value) for value in region.get("rect", [0, 0, 0, 0]))
        tolerance = int(region.get("tolerance", 0))
        try:
            actual_image: DecodedImage = decode_png_file(artifact_path) if artifact_path else None
            if actual_image is None:
                checks.append(Check("region_compare", False, "reference present", "no image"))
            else:
                comparisons = []
                for reference in references:
                    reference_path = str(reference)
                    if reference_dir and os.path.isfile(os.path.join(reference_dir, os.path.basename(reference_path))):
                        reference_path = os.path.join(reference_dir, os.path.basename(reference_path))
                    elif scenario_dir:
                        candidate = os.path.join(scenario_dir, reference_path)
                        if os.path.isfile(candidate):
                            reference_path = candidate
                    comparison = compare_regions(decode_png_file(reference_path), actual_image, rect, tolerance=tolerance)
                    comparisons.append((str(reference), comparison))
                matched_reference, comparison = next(
                    ((name, value) for name, value in comparisons if value.equal), comparisons[0]
                )
                checks.append(
                    Check(
                        "region_compare",
                        comparison.equal,
                        {"rect": list(rect), "tolerance": tolerance},
                        {
                            "diff_pixel_count": comparison.diff_pixel_count,
                            "max_channel_diff": comparison.max_channel_diff,
                        },
                    )
                )
                measured["region"] = comparison.to_dict()
                measured["matched_reference"] = matched_reference if comparison.equal else None
        except (PngError, OSError) as exc:
            checks.append(Check("region_compare", False, "decodable PNG", str(exc)))

    return checks, measured
