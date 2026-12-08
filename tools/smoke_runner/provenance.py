"""Provenance collection for the run records (design section 4).

Every run record carries the fixed identity of what was executed:

``schema_version``, ticket, stage, actor, session, run id, baseline/head,
product claims digest, profile path/hash, scenario/comparator/runner hashes,
launch binary and input hashes, locale/timezone, started/ended UTC and the
monotonic duration of the run.

Environment dependent values are recorded as provenance only.  They are
never mixed into a pixel, memory or timing expectation.
"""

from __future__ import annotations

import hashlib
import json
import os
import subprocess
from datetime import datetime, timezone
from typing import Any, Dict, List, Optional

PROVENANCE_SCHEMA_VERSION = 1

RUNNER_PACKAGE_DIR = os.path.dirname(os.path.abspath(__file__))


def sha256_file(path: str) -> Optional[str]:
    """Returns the SHA-256 of a file or None when it does not exist."""
    if not os.path.isfile(path):
        return None
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def utc_now_iso() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"


def _git(root: str, *arguments: str) -> Optional[str]:
    try:
        completed = subprocess.run(
            ["git", "-C", root, *arguments],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            timeout=30,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if completed.returncode != 0:
        return None
    return completed.stdout.decode("utf-8", errors="replace").strip()


def git_state(root: str) -> Dict[str, Any]:
    """Reads the commit, the branch and the dirty state of the checkout."""
    head = _git(root, "rev-parse", "HEAD")
    branch = _git(root, "rev-parse", "--abbrev-ref", "HEAD")
    status = _git(root, "status", "--porcelain") or ""
    dirty_files = [line[3:].strip() for line in status.splitlines() if line.strip()]
    return {
        "commit": head,
        "branch": branch,
        "dirty": bool(dirty_files),
        "dirty_files": sorted(dirty_files),
    }


def kk_ticket_info(ticket: str, root: str, actor: Optional[str] = None) -> Dict[str, Any]:
    """Reads the workflow state of a ticket: status, session and baseline.

    The workflow state is provenance of the ticket.  It is never the verdict
    of a smoke execution.
    """
    info: Dict[str, Any] = {
        "status": "unavailable",
        "session": "",
        "baseline": None,
        "error": "",
    }
    if not ticket:
        info["error"] = "no ticket was given"
        return info
    command = ["kk", "show", ticket, "--json"]
    if actor:
        command.extend(["--actor", actor])
    try:
        completed = subprocess.run(
            command,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            timeout=30,
            cwd=root,
            check=False,
        )
    except (OSError, subprocess.SubprocessError) as exc:
        info["error"] = f"the workflow tool is not reachable: {exc}"
        return info
    if completed.returncode != 0:
        info["error"] = "the workflow tool refused the query"
        return info
    try:
        document = json.loads(completed.stdout.decode("utf-8"))
        ticket_document = document["ticket"]
        info["status"] = str(ticket_document.get("status", "unknown"))
        baseline = json.loads(ticket_document.get("baseline_json") or "{}")
        info["baseline"] = {
            "source": "kk_ticket_baseline",
            "head": baseline.get("head"),
            "dirty_hash": baseline.get("dirtyHash"),
            "captured_at": baseline.get("capturedAt"),
        }
    except (ValueError, KeyError, TypeError):
        info["error"] = "the workflow answer is not readable"
        return info
    sessions = document.get("sessions") or []
    for session in sessions:
        if not session.get("ended_at"):
            info["session"] = str(session.get("session_id", ""))
            break
    if not info["session"] and sessions:
        info["session"] = str(sessions[-1].get("session_id", ""))
    return info


def ticket_baseline(ticket: str, root: str, actor: Optional[str] = None) -> Dict[str, Any]:
    """Reads the ticket baseline of the workflow database.

    The baseline is provenance: it states which commit the ticket was opened
    against.  When the workflow database is not reachable the current commit
    is recorded instead and the source is stated explicitly.
    """
    fallback = {"source": "git_head", "head": git_state(root).get("commit")}
    if not ticket:
        return fallback
    info = kk_ticket_info(ticket, root, actor)
    baseline = info.get("baseline")
    if isinstance(baseline, dict) and baseline.get("head"):
        return baseline
    return fallback


def runner_hashes(root: str) -> Dict[str, str]:
    """Hashes every source file of the runner package."""
    hashes: Dict[str, str] = {}
    package = os.path.join(root, "tools", "smoke_runner")
    for name in sorted(os.listdir(package)):
        if not name.endswith(".py"):
            continue
        digest = sha256_file(os.path.join(package, name))
        if digest:
            hashes[f"tools/smoke_runner/{name}"] = digest
    return hashes


def profile_inputs(root: str, profile_path: str, profile: Dict[str, Any]) -> Dict[str, Any]:
    """Hashes the launch binary and every input the profile binds."""
    profile_dir = os.path.dirname(os.path.abspath(profile_path))
    inputs: Dict[str, Any] = {}

    binary = profile.get("binary") or {}
    binary_path = os.path.join(profile_dir, str(binary.get("path", "")))
    inputs["binary"] = {
        "path": os.path.relpath(binary_path, root),
        "sha256": sha256_file(binary_path),
        "expected_sha256": binary.get("sha256"),
        "byte_count": os.path.getsize(binary_path) if os.path.isfile(binary_path) else None,
    }

    roms: List[Dict[str, Any]] = []
    for item in profile.get("rom") or []:
        path = os.path.join(profile_dir, str(item.get("path", "")))
        roms.append(
            {
                "path": os.path.relpath(path, root),
                "sha256": sha256_file(path),
                "expected_sha256": item.get("sha256"),
            }
        )
    inputs["rom"] = roms

    for key in ("config", "media", "guest_source", "guest_binary", "comparator"):
        item = profile.get(key) or {}
        if not isinstance(item, dict) or not item.get("path"):
            continue
        path = os.path.join(profile_dir, str(item["path"]))
        inputs[key] = {
            "path": os.path.relpath(path, root),
            "sha256": sha256_file(path),
            "expected_sha256": item.get("sha256"),
            "byte_count": os.path.getsize(path) if os.path.isfile(path) else None,
        }
    return inputs


def environment_state() -> Dict[str, Any]:
    """Records the locale and the timezone of the execution host."""
    locale = os.environ.get("LC_ALL") or os.environ.get("LC_CTYPE") or os.environ.get("LANG") or ""
    timezone_name = os.environ.get("TZ") or ""
    if not timezone_name:
        try:
            link = os.readlink("/etc/localtime")
            timezone_name = link.split("zoneinfo/", 1)[-1]
        except OSError:
            timezone_name = ""
    try:
        offset = datetime.now(timezone.utc).astimezone().strftime("%z")
    except (ValueError, OSError):
        offset = ""
    return {
        "locale": locale,
        "timezone": timezone_name,
        "utc_offset": offset,
    }


def build_provenance(
    *,
    root: str,
    ticket: str,
    stage: str,
    actor: str,
    session: str,
    run_id: str,
    profile_path: str,
    profile: Dict[str, Any],
    scenario_paths: List[str],
    claims_path: Optional[str] = None,
    baseline_actor: Optional[str] = None,
) -> Dict[str, Any]:
    """Builds the provenance block of one run record."""
    profile_abs = os.path.abspath(profile_path)
    scenarios: List[Dict[str, Any]] = []
    for path in scenario_paths:
        absolute = os.path.abspath(path)
        try:
            with open(absolute, "r", encoding="utf-8") as handle:
                document = json.load(handle)
            scenario_id = str(document.get("scenario_id", os.path.basename(absolute)))
        except (OSError, ValueError):
            scenario_id = os.path.basename(absolute)
        scenarios.append(
            {
                "id": scenario_id,
                "path": os.path.relpath(absolute, root),
                "sha256": sha256_file(absolute),
            }
        )

    claims_block: Dict[str, Any] = {"path": None, "sha256": None, "entries": 0}
    if claims_path:
        claims_abs = os.path.abspath(claims_path)
        claims_block["path"] = os.path.relpath(claims_abs, root)
        claims_block["sha256"] = sha256_file(claims_abs)
        try:
            with open(claims_abs, "r", encoding="utf-8") as handle:
                claims_block["entries"] = len(json.load(handle))
        except (OSError, ValueError):
            claims_block["entries"] = 0

    comparator = (profile.get("comparator") or {}) if isinstance(profile.get("comparator"), dict) else {}
    comparator_path = (
        os.path.join(os.path.dirname(profile_abs), str(comparator.get("path", ""))) if comparator else None
    )

    return {
        "schema_version": PROVENANCE_SCHEMA_VERSION,
        "ticket": ticket,
        "stage": stage,
        "actor": actor,
        "session": session,
        "run_id": run_id,
        "baseline": ticket_baseline(ticket, root, baseline_actor),
        "head": git_state(root),
        "product_claims": claims_block,
        "profile": {
            "path": os.path.relpath(profile_abs, root),
            "sha256": sha256_file(profile_abs),
            "profile_id": profile.get("profile_id"),
            "machine": profile.get("machine"),
        },
        "scenarios": scenarios,
        "comparator": {
            "path": os.path.relpath(comparator_path, root) if comparator_path else None,
            "sha256": sha256_file(comparator_path) if comparator_path else None,
        },
        "runner": runner_hashes(root),
        "launch": {
            "argv_template": (profile.get("launch") or {}).get("argv_template"),
            "cwd": (profile.get("launch") or {}).get("cwd"),
            "inputs": profile_inputs(root, profile_abs, profile),
        },
        "environment": environment_state(),
        "started_utc": utc_now_iso(),
    }
