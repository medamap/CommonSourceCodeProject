#!/usr/bin/env python3
"""Build driver of the NeoCSCP macOS apps (TEM-0234, TEM-0242).

One command builds the app bundle of one machine or of every machine of the
canonical list (the 122 emulators of ``readme.txt``).

    NeoCSCP/BuildBatch/build --platform mac --machine x1turbo
    NeoCSCP/BuildBatch/build --platform mac --all
    NeoCSCP/BuildBatch/build --platform mac --all --release

The artifacts of a run are written to
``NeoCSCP/BuildBatch/{platform}_{yyyymmdd-hhmmss}/``:

    {machine}.app                       the built bundle (the only content of
                                        the artifact folder)

and everything else goes to
``NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}/``:

    generation/                         the output of the generation stage
    precheck/                           the output of the frontend precheck
    machines/{machine}/                 the intermediates of the machine
                                        (obj, bin, slices, logs, manifest.json)
    ledger.jsonl                        the machine readable ledger (appended)
    ledger.txt                          the human readable ledger (appended)
    summary.json                        the summary of the run

The ledger is appended after every machine, so an interrupted run keeps the
machines that are already done.  A failed machine never stops the run.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
import zipfile
from datetime import datetime
from pathlib import Path
from typing import Dict, List, Optional, Sequence

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    __package__ = "tools.neocscp"

from .canonical import Refusal
from .machine_plan import resolve_canonical_machines
from .mac_app_bundle import build_machine_app, sha256_file
from .platforms import run_stamp as platform_run_stamp

ROOT = Path(__file__).resolve().parents[2]
BATCH_ROOT = ROOT / "NeoCSCP" / "BuildBatch"
LAUNCHER_SOURCE = ROOT / "tools" / "neocscp" / "neocscp_launcher.c"


def run_stamp(platform: str) -> str:
    """The name of a run: ``{platform}_{yyyymmdd-hhmmss}`` (TEM-0242)."""
    return platform_run_stamp(platform)


def canonical_machine_list(root: Path = ROOT) -> List[Dict[str, object]]:
    """The canonical machine list: the emulators of readme.txt with their target."""
    rows = resolve_canonical_machines(root)
    machines: List[Dict[str, object]] = []
    for row in rows:
        machines.append({
            "readme_line": row["readme_line"],
            "manufacturer": row["manufacturer"],
            "project_name": row["project_name"],
            "description": row["description"],
            "machine": row["machine"],
            "device_name": row.get("device_name"),
            "status": row["status"],
        })
    return machines


class Ledger:
    """The incremental ledger of a run (machine readable and human readable)."""

    def __init__(self, run_dir: Path):
        self.run_dir = run_dir
        self.jsonl_path = run_dir / "ledger.jsonl"
        self.text_path = run_dir / "ledger.txt"
        self.records: List[Dict[str, object]] = []

    def append(self, record: Dict[str, object]) -> None:
        self.records.append(record)
        with self.jsonl_path.open("a", encoding="utf-8") as fp:
            fp.write(json.dumps(record, ensure_ascii=False, sort_keys=True) + "\n")
            fp.flush()
            os.fsync(fp.fileno())
        with self.text_path.open("a", encoding="utf-8") as fp:
            fp.write(format_ledger_line(record) + "\n")
            fp.flush()
            os.fsync(fp.fileno())


def format_ledger_line(record: Dict[str, object]) -> str:
    status = "PASS" if record.get("status") == "success" else "FAIL"
    machine = record.get("machine")
    seconds = record.get("duration_seconds")
    detail = (record.get("app_path") if status == "PASS"
              else str(record.get("reason", "")).splitlines()[0][:300])
    return f"{status}\t{machine}\t{seconds}s\t{detail}"


def summarize(records: Sequence[Dict[str, object]]) -> Dict[str, object]:
    succeeded = [r for r in records if r.get("status") == "success"]
    failed = [r for r in records if r.get("status") != "success"]
    reasons: Dict[str, int] = {}
    for record in failed:
        reason = str(record.get("reason", "")).split("\n")[0][:160]
        reasons[reason] = reasons.get(reason, 0) + 1
    return {
        "total": len(records),
        "succeeded": len(succeeded),
        "failed": len(failed),
        "succeeded_machines": [r["machine"] for r in succeeded],
        "failed_machines": [{"machine": r["machine"], "reason": r.get("reason")}
                            for r in failed],
        "reason_histogram": reasons,
    }


ERROR_MARKERS = (
    "error:", "Undefined symbols", "ld:", "fatal error", "No such file or directory",
    "ABORT:", "Traceback",
)


def summarize_failure(exc: Exception, limit: int = 12) -> str:
    """Turn an exception into a short, readable reason for the ledger."""
    text = f"{type(exc).__name__}: {exc}"
    lines = [line.rstrip() for line in text.splitlines()]
    interesting = [line for line in lines if any(marker in line for marker in ERROR_MARKERS)]
    if interesting:
        # The linker prints the whole command first; the reason is the tail.
        head = interesting[0]
        tail = interesting[1:]
        if len(tail) > limit:
            tail = tail[:limit]
        reason = "\n".join([head] + tail)
    else:
        reason = "\n".join(lines[:limit])
    if len(reason) > 4000:
        reason = reason[:4000] + "\n... (truncated)"
    return reason


def build_one_machine(
    machine: str,
    artifact_dir: Path,
    works_dir: Path,
    platform: str,
    sign: bool = True,
    with_launcher: bool = True,
    reuse_objects: bool = False,
) -> Dict[str, object]:
    """Build one machine and return its ledger record.

    TEM-0242: the intermediates of the machine (the objects, the binaries,
    the logs, the manifest) are written to the work directory
    (``works/{platform}_{stamp}/machines/{machine}/``) and only the finished
    bundle is moved into the artifact folder (``{platform}_{stamp}/``), which
    holds nothing but the ``.app`` bundles.
    """
    started = time.time()
    artifact_dir = Path(artifact_dir)
    works_dir = Path(works_dir)
    machine_dir = works_dir / "machines" / machine
    if machine_dir.exists():
        raise RuntimeError(f"ABORT: the machine directory already exists: {machine_dir}")
    machine_dir.mkdir(parents=True, exist_ok=True)
    artifact_bundle = artifact_dir / f"{machine}.app"
    if artifact_bundle.exists():
        raise RuntimeError(f"ABORT: the bundle already exists: {artifact_bundle}")
    record: Dict[str, object] = {
        "machine": machine,
        "platform": platform,
        "started_at": datetime.now().isoformat(timespec="seconds"),
    }
    try:
        build_record = build_machine_app(
            machine,
            out_dir=machine_dir,
            rc_dir=ROOT / "src" / "res",
            app_name=machine,
            executable_name=machine,
            manifest_out=machine_dir / "manifest.json",
            launcher_source=LAUNCHER_SOURCE if with_launcher else None,
            sign=sign,
            reuse_objects=reuse_objects,
        )
        bundle = Path(str(build_record["bundle"]["path"]))
        artifact_dir.mkdir(parents=True, exist_ok=True)
        shutil.move(str(bundle), str(artifact_bundle))
        record.update({
            "status": "success",
            "app_path": artifact_bundle.as_posix(),
            "app_sha256": build_record["bundle"]["executable_sha256"],
            "work_dir": machine_dir.as_posix(),
            "manifest": (machine_dir / "manifest.json").as_posix(),
            "architectures": build_record["fat_binary"]["architectures"],
            "slices": [{"arch": s["arch"], "min_macos": s["min_macos"],
                        "sha256": s["sha256"]} for s in build_record["slices"]],
            "codesigned": bool(build_record.get("codesign")),
            "verification": build_record.get("verification"),
        })
    except Exception as exc:  # a failed machine never stops the run
        record.update({
            "status": "failure",
            "reason": summarize_failure(exc),
            "reason_type": type(exc).__name__,
            "log_dir": (machine_dir / "logs").as_posix(),
            "work_dir": machine_dir.as_posix(),
        })
    record["duration_seconds"] = round(time.time() - started, 2)
    record["finished_at"] = datetime.now().isoformat(timespec="seconds")
    return record


def zip_app(app_dir: Path, zip_path: Path) -> Dict[str, object]:
    """Zip one .app bundle, keeping the symlinks and the executable bits."""
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    entries: List[str] = []
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(app_dir.rglob("*")):
            relative = path.relative_to(app_dir.parent)
            if path.is_symlink():
                info = zipfile.ZipInfo(str(relative))
                info.create_system = 3
                info.external_attr = (0o120777 << 16)
                archive.writestr(info, path.readlink().as_posix())
                entries.append(str(relative))
                continue
            if path.is_dir():
                info = zipfile.ZipInfo(str(relative) + "/")
                info.create_system = 3
                info.external_attr = (0o40755 << 16) | 0x10
                archive.writestr(info, b"")
                entries.append(str(relative) + "/")
                continue
            info = zipfile.ZipInfo(str(relative))
            info.create_system = 3
            mode = path.stat().st_mode
            info.external_attr = ((mode & 0xFFFF) << 16)
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, path.read_bytes())
            entries.append(str(relative))
    return {"zip": zip_path.as_posix(), "sha256": sha256_file(zip_path),
            "entries": len(entries)}


def zip_directory(directory: Path, zip_path: Path) -> Dict[str, object]:
    """Zip the content of a directory, keeping the symlinks and the modes.

    The zip of the artifact folder holds the ``.app`` bundles and nothing
    else (TEM-0242): the bundles are at the root of the zip.
    """
    directory = Path(directory)
    zip_path = Path(zip_path)
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    entries: List[str] = []
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(directory.rglob("*")):
            relative = path.relative_to(directory)
            if path.is_symlink():
                info = zipfile.ZipInfo(str(relative))
                info.create_system = 3
                info.external_attr = (0o120777 << 16)
                archive.writestr(info, path.readlink().as_posix())
                entries.append(str(relative))
                continue
            if path.is_dir():
                info = zipfile.ZipInfo(str(relative) + "/")
                info.create_system = 3
                info.external_attr = (0o40755 << 16) | 0x10
                archive.writestr(info, b"")
                entries.append(str(relative) + "/")
                continue
            info = zipfile.ZipInfo(str(relative))
            info.create_system = 3
            mode = path.stat().st_mode
            info.external_attr = ((mode & 0xFFFF) << 16)
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, path.read_bytes())
            entries.append(str(relative))
    return {"zip": zip_path.as_posix(), "sha256": sha256_file(zip_path),
            "entries": len(entries)}


def prepare_release(
    artifact_dir: Path,
    records: Sequence[Dict[str, object]],
    works_dir: Optional[Path] = None,
    release_root: Optional[Path] = None,
    run_name: Optional[str] = None,
) -> Dict[str, object]:
    """Zip the artifact folder and write the checksum list (TEM-0242).

    The zip is made from the artifact folder (its content is only the ``.app``
    bundles) and it is written next to the artifact folder.  The checksum
    list is written OUTSIDE the artifact folder too, so the artifact folder
    itself holds nothing but the bundles and can be zipped as it is.
    """
    artifact_dir = Path(artifact_dir)
    works_dir = Path(works_dir) if works_dir is not None else artifact_dir.parent / "works" / artifact_dir.name
    release_root = Path(release_root) if release_root is not None else artifact_dir.parent
    run_name = run_name or artifact_dir.name

    zip_path = release_root / f"{run_name}.zip"
    zip_record = zip_directory(artifact_dir, zip_path)

    checksum_lines = [f"{zip_record['sha256']}  {zip_path.name}"]
    checksum_path = release_root / "SHA256SUMS"
    checksum_path.write_text("\n".join(checksum_lines) + "\n", encoding="utf-8")
    run_checksum_path = release_root / f"{run_name}.SHA256SUMS"
    run_checksum_path.write_text("\n".join(checksum_lines) + "\n", encoding="utf-8")

    note_dir = works_dir / "release"
    note_dir.mkdir(parents=True, exist_ok=True)
    note_path = note_dir / "RELEASE-NOTE-DRAFT.md"
    note_path.write_text(
        render_release_note(artifact_dir, records, [zip_record]), encoding="utf-8")
    return {
        "artifact_dir": artifact_dir.as_posix(),
        "zip": zip_record["zip"],
        "zip_sha256": zip_record["sha256"],
        "zip_entries": zip_record["entries"],
        "checksum_file": checksum_path.as_posix(),
        "run_checksum_file": run_checksum_path.as_posix(),
        "release_note": note_path.as_posix(),
    }


def render_release_note(
    artifact_dir: Path,
    records: Sequence[Dict[str, object]],
    zips: Sequence[Dict[str, object]],
) -> str:
    summary = summarize(records)
    lines: List[str] = []
    lines.append("# DRAFT release note - NeoCSCP macOS apps (batch build)")
    lines.append("")
    lines.append(f"- Artifact folder: `{artifact_dir.as_posix()}`")
    lines.append(f"- Built: {datetime.now().isoformat(timespec='seconds')}")
    lines.append(f"- Machines attempted: {summary['total']}")
    lines.append(f"- Succeeded: {summary['succeeded']}")
    lines.append(f"- Failed: {summary['failed']}")
    lines.append("")
    lines.append("## Signature and notarization status")
    lines.append("")
    lines.append(
        "**This distribution is NOT notarized.** The boss is not a member of the "
        "Apple Developer Program, so notarization is not possible at this time. "
        "The bundles are signed ad-hoc (`codesign --sign -`), following the "
        "existing build convention (`codesign_app_bundle`), and are distributed "
        "as an UNNOTARIZED distribution. On first launch the user has to accept "
        "the ad-hoc signature (Gatekeeper: right click -> Open).")
    lines.append("")
    lines.append("## Artifacts")
    lines.append("")
    lines.append(
        "- the artifact folder holds only the `.app` bundles, one per machine, "
        "directly inside it; the folder is zipped as it is")
    lines.append(
        "- the zip of the artifact folder is written next to the artifact folder "
        "and its content is only the `.app` bundles")
    lines.append(
        "- `SHA256SUMS` is written next to the artifact folder (outside of it), "
        "so the artifact folder itself holds nothing but the bundles")
    lines.append(
        "- the ledgers of the run (`ledger.jsonl`, `ledger.txt`, `summary.json`) "
        "live in the work directory `NeoCSCP/BuildBatch/works/{platform}_{stamp}/`")
    lines.append("")
    lines.append("## Checksums")
    lines.append("")
    lines.append("```")
    for item in zips:
        lines.append(f"{item['sha256']}  {Path(str(item['zip'])).name}")
    lines.append("```")
    lines.append("")
    lines.append("## Build ledger")
    lines.append("")
    lines.append("| machine | result | duration (s) | detail |")
    lines.append("| --- | --- | --- | --- |")
    for record in records:
        result = "success" if record.get("status") == "success" else "failure"
        if result == "success":
            detail = str(record.get("app_path", ""))
        else:
            reason = str(record.get("reason", ""))
            detail = reason.splitlines()[0] if reason else ""
            detail = detail.replace("|", "\\|")
        lines.append(
            f"| {record.get('machine')} | {result} | {record.get('duration_seconds')} | {detail} |")
    lines.append("")
    failures = [r for r in records if r.get("status") != "success"]
    if failures:
        lines.append("## Failures")
        lines.append("")
        for record in failures:
            lines.append(f"### {record.get('machine')}")
            lines.append("")
            lines.append("```")
            lines.append(str(record.get("reason", "")))
            lines.append("```")
            lines.append("")
    return "\n".join(lines) + "\n"


def main(argv: Optional[Sequence[str]] = None) -> int:
    """The command line of the driver (TEM-0244: the single entry point).

    The whole pipeline (the generation, the frontend precheck, the build and
    the ledgers) lives in :mod:`tools.neocscp.allexecute`; this function is
    the same command, so there is one entry point and not two.
    """
    from .allexecute import main as pipeline_main

    return pipeline_main(argv)


if __name__ == "__main__":
    sys.exit(main())
