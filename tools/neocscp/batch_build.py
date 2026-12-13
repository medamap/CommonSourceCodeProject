#!/usr/bin/env python3
"""Build driver of the NeoCSCP macOS apps (TEM-0234, TEM-0242).

One command builds the app bundle of one machine or of every machine of the
canonical list (the 122 emulators of ``readme.txt``).

    NeoCSCP/BuildBatch/build --platform mac --machine x1turbo
    NeoCSCP/BuildBatch/build --platform mac --all
    NeoCSCP/BuildBatch/build --platform mac --all --release

The artifacts of a run are written to
``NeoCSCP/BuildBatch/{platform}_{yyyymmdd}/``:

    {machine}.app                       the built bundle (one per machine,
                                        directly inside the artifact folder)
    SHA256SUMS                          the checksums of the bundles of the
                                        folder, regenerated from the content
                                        of the folder

and everything else goes to
``NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}/``:

    generation/                         the output of the generation stage
    precheck/                           the output of the frontend precheck
    machines/{machine}/                 the intermediates of the machine
                                        (obj, bin, slices, logs, manifest.json)
    ledger.jsonl                        the machine readable ledger (appended)
    ledger.txt                          the human readable ledger (appended)
    summary.json                        the summary of the run

TEM-0263: the artifact folder carries the date only (no time), so a rebuild
of the same day and the same platform lands in the SAME folder: the bundle of
the machine is replaced by the new build and ``SHA256SUMS`` is regenerated
from the content of the folder.  The work directory keeps the time, so the
runs of one day stay separated from each other.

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
from .mac_app_bundle import CodesignError, build_machine_app, sha256_file
from .platforms import artifact_stamp as platform_artifact_stamp
from .platforms import run_stamp as platform_run_stamp

ROOT = Path(__file__).resolve().parents[2]
BATCH_ROOT = ROOT / "NeoCSCP" / "BuildBatch"
LAUNCHER_SOURCE = ROOT / "tools" / "neocscp" / "neocscp_launcher.c"

#: The name of the checksum list inside the artifact folder (TEM-0263).
ARTIFACT_CHECKSUMS = "SHA256SUMS"


def run_stamp(platform: str) -> str:
    """The name of the work directory of a run: ``{platform}_{yyyymmdd-hhmmss}``
    (TEM-0242)."""
    return platform_run_stamp(platform)


def artifact_stamp(platform: str) -> str:
    """The name of the artifact folder of a run: ``{platform}_{yyyymmdd}``
    (TEM-0263: the date only, no time)."""
    return platform_artifact_stamp(platform)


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
    if status == "FAIL" and record.get("reason_type") == "CodesignError":
        detail = str(record.get("reason", ""))
    line = f"{status}\t{machine}\t{seconds}s\t{detail}"
    # TEM-0283: the signing identity is part of the ledger line, so an
    # ad-hoc signed run is visible at a glance in ledger.txt.
    signing = record.get("signing")
    if isinstance(signing, dict) and signing.get("note"):
        line += f"\t[{signing.get('mode', '?')}] {signing['note']}"
    return line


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
    if isinstance(exc, CodesignError):
        return f"{type(exc).__name__}: {exc}"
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


def install_bundle(bundle: Path, artifact_bundle: Path) -> bool:
    """Put the built bundle into the artifact folder (TEM-0263).

    The artifact folder carries the date only, so a rebuild of the same day
    and the same platform finds the bundle of the machine already there.  The
    old bundle is then REPLACED by the new build: the replacement is the
    semantics of the build itself (the bundle that is there is the output of
    the earlier build of the same machine of the same day), not a manual
    deletion by the caller.

    A bundle of ANOTHER machine that is not part of this build is not touched
    here; what happens to it is decided by the auditor (see the report of
    TEM-0263).

    True when a bundle was replaced.
    """
    bundle = Path(bundle)
    artifact_bundle = Path(artifact_bundle)
    replaced = False
    if artifact_bundle.exists():
        shutil.rmtree(artifact_bundle)
        replaced = True
    artifact_bundle.parent.mkdir(parents=True, exist_ok=True)
    shutil.move(str(bundle), str(artifact_bundle))
    return replaced


def bundle_sha256(bundle: Path) -> str:
    """The sha256 of a bundle: the digests of its files, in a fixed order.

    A bundle is a directory, so the digest is taken over the relative path
    and the digest of every file of the bundle (the symlinks are taken as
    their target).  The same content always gives the same digest.
    """
    bundle = Path(bundle)
    digest = hashlib.sha256()
    entries = sorted((path for path in bundle.rglob("*")
                       if path.is_file() or path.is_symlink()),
                      key=lambda path: path.relative_to(bundle).as_posix())
    for path in entries:
        relative = path.relative_to(bundle).as_posix()
        digest.update(relative.encode("utf-8") + b"\0")
        if path.is_symlink():
            digest.update(b"L" + path.readlink().as_posix().encode("utf-8"))
        else:
            digest.update(b"F" + sha256_file(path).encode("ascii"))
        digest.update(b"\n")
    return digest.hexdigest()


def write_artifact_checksums(artifact_dir: Path) -> Dict[str, object]:
    """Write ``SHA256SUMS`` of the artifact folder from its current content.

    The checksum list is written INSIDE the artifact folder (TEM-0263) and it
    holds one line per bundle of the folder, with the digest of the bundle.
    It is regenerated after every build, so a rebuild of the same day updates
    it: the list always describes the content of the folder.
    """
    artifact_dir = Path(artifact_dir)
    lines: List[str] = []
    bundles: List[str] = []
    for bundle in sorted(artifact_dir.glob("*.app")):
        bundles.append(bundle.name)
        lines.append(f"{bundle_sha256(bundle)}  {bundle.name}")
    checksum_path = artifact_dir / ARTIFACT_CHECKSUMS
    checksum_path.write_text(
        ("\n".join(lines) + "\n") if lines else "", encoding="utf-8")
    return {"checksum_file": checksum_path.as_posix(), "bundles": bundles}


def build_one_machine(
    machine: str,
    artifact_dir: Path,
    works_dir: Path,
    platform: str,
    sign: bool = True,
    identity: Optional[str] = None,
    signing: Optional[Dict[str, object]] = None,
    fallback_to_adhoc: bool = True,
    with_launcher: bool = True,
    reuse_objects: bool = False,
) -> Dict[str, object]:
    """Build one machine and return its ledger record.

    TEM-0242: the intermediates of the machine (the objects, the binaries,
    the logs, the manifest) are written to the work directory
    (``works/{platform}_{stamp}/machines/{machine}/``) and only the finished
    bundle is moved into the artifact folder (``{platform}_{yyyymmdd}/``).

    TEM-0263: the artifact folder carries the date only, so a rebuild of the
    same day finds the bundle of the machine already there; it is REPLACED by
    the new build (see :func:`install_bundle`).
    """
    started = time.time()
    artifact_dir = Path(artifact_dir)
    works_dir = Path(works_dir)
    machine_dir = works_dir / "machines" / machine
    if machine_dir.exists():
        raise RuntimeError(f"ABORT: the machine directory already exists: {machine_dir}")
    machine_dir.mkdir(parents=True, exist_ok=True)
    artifact_bundle = artifact_dir / f"{machine}.app"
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
            identity=identity,
            fallback_to_adhoc=fallback_to_adhoc,
            reuse_objects=reuse_objects,
        )
        bundle = Path(str(build_record["bundle"]["path"]))
        replaced = install_bundle(bundle, artifact_bundle)
        record.update({
            "status": "success",
            "app_path": artifact_bundle.as_posix(),
            "app_sha256": build_record["bundle"]["executable_sha256"],
            "replaced_previous_bundle": replaced,
            "work_dir": machine_dir.as_posix(),
            "manifest": (machine_dir / "manifest.json").as_posix(),
            "architectures": build_record["fat_binary"]["architectures"],
            "slices": [{"arch": s["arch"], "min_macos": s["min_macos"],
                        "sha256": s["sha256"]} for s in build_record["slices"]],
            "codesigned": bool(build_record.get("codesign")),
            "verification": build_record.get("verification"),
        })
        if signing is not None:
            # TEM-0283: the ledger of the run says WHICH identity signed the
            # bundle, so a run that fell back to the ad-hoc signature is
            # visible in the ledger and not only in the build log.
            record["signing"] = dict(signing)
            fallback = (build_record.get("codesign") or {}).get("identity_fallback")
            if fallback:
                record["signing"]["mode"] = "adhoc"
                record["signing"]["note"] = fallback["note"]
                record["signing"]["identity"] = "-"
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

    The zip is made from the artifact folder (its content is the ``.app``
    bundles and the ``SHA256SUMS`` of the folder) and it is written next to
    the artifact folder.  The checksum list of the RELEASE (the digest of the
    zip) is written OUTSIDE the artifact folder, next to the zip; the
    checksum list of the bundles (``SHA256SUMS``) is inside the artifact
    folder and is regenerated from the content of the folder after every
    build (TEM-0263).
    """
    artifact_dir = Path(artifact_dir)
    # The caller (allexecute) always passes the work directory of the run; the
    # fallback is only the name of the artifact folder (TEM-0263: the name of
    # the artifact folder carries no time any more).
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
    # TEM-0283: the release note says WHICH identity signed the bundles of
    # the run (the local certificate, or the ad-hoc signature).
    signing = None
    for record in records:
        candidate = record.get("signing")
        if isinstance(candidate, dict):
            signing = candidate
            break
    if signing and signing.get("mode") == "certificate":
        signature_line = (
            f"The bundles are signed with the code signing identity "
            f"`{signing.get('requested') or signing.get('sha1')}` "
            f"(`codesign --sign`), following the signing convention of "
            f"`codesign_app_bundle`."
        )
    elif signing and signing.get("mode") == "none":
        signature_line = (
            "The bundles of this run are NOT signed (`--no-sign`)."
        )
    else:
        signature_line = (
            "The bundles are signed ad-hoc (`codesign --sign -`), following the "
            "existing build convention (`codesign_app_bundle`)."
        )
    lines.append(
        "**This distribution is NOT notarized.** The boss is not a member of the "
        "Apple Developer Program, so notarization is not possible at this time. "
        + signature_line +
        " The distribution is an UNNOTARIZED distribution. On first launch the "
        "user has to accept the signature (Gatekeeper: right click -> Open).")
    lines.append("")
    lines.append("## Artifacts")
    lines.append("")
    lines.append(
        "- the artifact folder holds the `.app` bundles, one per machine, "
        "directly inside it, and the `SHA256SUMS` of the bundles")
    lines.append(
        "- the zip of the artifact folder is written next to the artifact folder "
        "and its content is the `.app` bundles and the `SHA256SUMS` of the folder")
    lines.append(
        "- the `SHA256SUMS` inside the artifact folder holds the digest of every "
        "bundle of the folder; it is regenerated from the content of the folder "
        "after every build, so a rebuild of the same day updates it")
    lines.append(
        "- the `SHA256SUMS` next to the artifact folder holds the digest of the "
        "zip of the release")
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
