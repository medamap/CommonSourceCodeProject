"""Evidence records: event log, manifest, hashing and result document."""

from __future__ import annotations

import hashlib
import json
import os
from dataclasses import dataclass, field
from datetime import datetime, timezone
from typing import Any, Dict, List, Optional

MANIFEST_SCHEMA_VERSION = 1


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def utc_now_iso() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"


def utc_now_run_id() -> str:
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    return f"{stamp}-{os.urandom(4).hex()}"


def write_json(path: str, payload: Any) -> None:
    """Writes a JSON document as UTF-8 with LF line endings."""
    text = json.dumps(payload, ensure_ascii=False, indent=2, sort_keys=False) + "\n"
    with open(path, "w", encoding="utf-8", newline="") as handle:
        handle.write(text)


def write_jsonl(path: str, rows: List[Any]) -> None:
    """Writes JSONL rows (one object per line)."""
    with open(path, "w", encoding="utf-8", newline="") as handle:
        for row in rows:
            handle.write(json.dumps(row, ensure_ascii=False, separators=(",", ":")) + "\n")


@dataclass
class EventLog:
    """Append-only event log of the attempt."""

    path: str
    rows: List[Dict[str, Any]] = field(default_factory=list)

    def record(
        self,
        kind: str,
        *,
        arm: str,
        request_id: Optional[str] = None,
        command: Optional[str] = None,
        sequence: Optional[int] = None,
        frame_index: Optional[int] = None,
        generation: Optional[int] = None,
        elapsed_ms: Optional[float] = None,
        detail: Optional[Dict[str, Any]] = None,
    ) -> Dict[str, Any]:
        row: Dict[str, Any] = {
            "kind": kind,
            "utc": utc_now_iso(),
            "arm": arm,
        }
        if elapsed_ms is not None:
            row["elapsed_ms"] = round(elapsed_ms, 3)
        if request_id is not None:
            row["request_id"] = request_id
        if command is not None:
            row["command"] = command
        if sequence is not None:
            row["sequence"] = sequence
        if frame_index is not None:
            row["frame_index"] = frame_index
        if generation is not None:
            row["generation"] = generation
        if detail:
            row["detail"] = detail
        self.rows.append(row)
        write_jsonl(self.path, self.rows)
        return row


def iter_run_files(run_dir: str) -> List[str]:
    """Enumerates regular files below ``run_dir`` as sorted relative POSIX paths."""
    found: List[str] = []
    for base, dirs, files in os.walk(run_dir):
        dirs.sort()
        for name in sorted(files):
            absolute = os.path.join(base, name)
            if os.path.islink(absolute) or not os.path.isfile(absolute):
                continue
            relative = os.path.relpath(absolute, run_dir)
            found.append(relative.replace(os.sep, "/"))
    return sorted(found)


def build_manifest(run_dir: str, run_id: str, machine: str) -> Dict[str, Any]:
    """Builds the manifest of every stored file of the attempt."""
    files: List[Dict[str, Any]] = []
    for relative in iter_run_files(run_dir):
        if relative in ("manifest.json", "manifest.sha256"):
            continue
        absolute = os.path.join(run_dir, relative)
        files.append(
            {
                "path": relative,
                "byte_count": os.path.getsize(absolute),
                "sha256": sha256_file(absolute),
            }
        )
    return {
        "schema_version": MANIFEST_SCHEMA_VERSION,
        "run_id": run_id,
        "machine": machine,
        "files": files,
    }


def write_manifest(run_dir: str, manifest: Dict[str, Any]) -> str:
    """Writes manifest.json and manifest.sha256; returns the manifest hash."""
    manifest_path = os.path.join(run_dir, "manifest.json")
    write_json(manifest_path, manifest)
    digest = sha256_file(manifest_path)
    with open(os.path.join(run_dir, "manifest.sha256"), "w", encoding="utf-8", newline="") as handle:
        handle.write(f"{digest}  manifest.json\n")
    return digest


def verify_manifest(run_dir: str) -> Dict[str, Any]:
    """Re-computes the manifest of a stored attempt and compares it."""
    manifest_path = os.path.join(run_dir, "manifest.json")
    summary_path = os.path.join(run_dir, "manifest.sha256")
    if not os.path.isfile(manifest_path) or not os.path.isfile(summary_path):
        return {"ok": False, "reason": "manifest or manifest.sha256 is missing"}
    with open(manifest_path, "rb") as handle:
        raw = handle.read()
    stored = json.loads(raw.decode("utf-8"))
    digest = sha256_bytes(raw)
    with open(summary_path, "r", encoding="utf-8") as handle:
        expected_line = handle.read().strip()
    expected_hash = expected_line.split()[0] if expected_line else ""
    recomputed = build_manifest(run_dir, stored.get("run_id", ""), stored.get("machine", ""))
    mismatches: List[str] = []
    if digest != expected_hash:
        mismatches.append("manifest.sha256 does not match manifest.json")
    if recomputed["files"] != stored.get("files", []):
        mismatches.append("stored files differ from the manifest entries")
    return {
        "ok": not mismatches,
        "manifest_sha256": digest,
        "expected_sha256": expected_hash,
        "file_count": len(stored.get("files", [])),
        "mismatches": mismatches,
    }
