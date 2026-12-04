#!/usr/bin/env python3
"""Build driver of the NeoCSCP macOS apps (TEM-0234).

One command builds the app bundle of one machine or of every machine of the
canonical list (the 122 emulators of ``readme.txt``).

    NeoCSCP/BuildBatch/build --platform mac --machine x1turbo
    NeoCSCP/BuildBatch/build --platform mac --all
    NeoCSCP/BuildBatch/build --platform mac --all --release

The artifacts of a run are written to
``NeoCSCP/BuildBatch/{platform}_{yyyymmdd_hhmmss}/``:

    machines/{machine}/{machine}.app   the built bundle
    machines/{machine}/logs/           the compile logs of the machine
    machines/{machine}/manifest.json   the build record of the machine
    ledger.jsonl                       the machine readable ledger (appended)
    ledger.txt                         the human readable ledger (appended)
    summary.json                       the summary of the run
    release/                           (with --release) zips, checksums, note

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

ROOT = Path(__file__).resolve().parents[2]
BATCH_ROOT = ROOT / "NeoCSCP" / "BuildBatch"
LAUNCHER_SOURCE = ROOT / "datastore" / "neocscp_launcher.c"


def run_stamp(platform: str) -> str:
    return f"{platform}_{datetime.now().strftime('%Y%m%d_%H%M%S')}"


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
    run_dir: Path,
    platform: str,
    sign: bool = True,
    with_launcher: bool = True,
    reuse_objects: bool = False,
) -> Dict[str, object]:
    """Build one machine and return its ledger record."""
    started = time.time()
    machine_dir = run_dir / "machines" / machine
    if machine_dir.exists():
        raise RuntimeError(f"ABORT: the machine directory already exists: {machine_dir}")
    machine_dir.mkdir(parents=True, exist_ok=True)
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
        bundle = build_record["bundle"]["path"]
        record.update({
            "status": "success",
            "app_path": bundle,
            "app_sha256": build_record["bundle"]["executable_sha256"],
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


def prepare_release(run_dir: Path, records: Sequence[Dict[str, object]]) -> Dict[str, object]:
    """Zip every built app, write the checksum list and the draft release note."""
    release_dir = run_dir / "release"
    zips_dir = release_dir / "zips"
    zips_dir.mkdir(parents=True, exist_ok=True)
    zips: List[Dict[str, object]] = []
    for record in records:
        if record.get("status") != "success":
            continue
        app_dir = Path(str(record["app_path"]))
        if not app_dir.is_dir():
            continue
        zip_path = zips_dir / f"{record['machine']}.zip"
        info = zip_app(app_dir, zip_path)
        zips.append({"machine": record["machine"], **info})

    checksum_lines = []
    for item in sorted(zips, key=lambda entry: entry["machine"]):
        checksum_lines.append(f"{item['sha256']}  zips/{item['machine']}.zip")
    checksum_path = release_dir / "SHA256SUMS.txt"
    checksum_path.write_text("\n".join(checksum_lines) + ("\n" if checksum_lines else ""),
                             encoding="utf-8")

    note_path = release_dir / "RELEASE-NOTE-DRAFT.md"
    note_path.write_text(render_release_note(run_dir, records, zips), encoding="utf-8")
    return {
        "release_dir": release_dir.as_posix(),
        "zips": zips,
        "checksum_file": checksum_path.as_posix(),
        "release_note": note_path.as_posix(),
    }


def render_release_note(
    run_dir: Path,
    records: Sequence[Dict[str, object]],
    zips: Sequence[Dict[str, object]],
) -> str:
    summary = summarize(records)
    lines: List[str] = []
    lines.append("# DRAFT release note - NeoCSCP macOS apps (batch build)")
    lines.append("")
    lines.append(f"- Run directory: `{run_dir.as_posix()}`")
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
    lines.append("- `zips/{machine}.zip` - one zip per successfully built machine")
    lines.append("- `SHA256SUMS.txt` - the sha256 checksum of every zip")
    lines.append("- `ledger.jsonl` / `ledger.txt` - the build ledger of the run")
    lines.append("")
    lines.append("## Checksums")
    lines.append("")
    lines.append("```")
    for item in sorted(zips, key=lambda entry: entry["machine"]):
        lines.append(f"{item['sha256']}  zips/{item['machine']}.zip")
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
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=str(ROOT))
    parser.add_argument("--platform", default="mac")
    parser.add_argument("--machine", action="append", default=[],
                        help="machine to build (repeatable)")
    parser.add_argument("--all", action="store_true",
                        help="build every machine of the canonical list")
    parser.add_argument("--out-dir", default=None,
                        help="run directory (default: NeoCSCP/BuildBatch/{platform}_{stamp})")
    parser.add_argument("--release", action="store_true",
                        help="zip the built apps, write the checksums and the release note")
    parser.add_argument("--no-sign", action="store_true", help="do not sign the bundles")
    parser.add_argument("--no-launcher", action="store_true",
                        help="do not install the resident-app launcher")
    parser.add_argument("--reuse-objects", action="store_true")

    args = parser.parse_args(argv)
    root = Path(args.root).resolve()
    if args.platform != "mac":
        print(json.dumps({"code": "UNSUPPORTED_PLATFORM", "platform": args.platform}))
        return 2

    machines: List[str] = list(args.machine)
    if args.all:
        for row in canonical_machine_list(root):
            if row["status"] != "resolved" or not row["machine"]:
                print(f"# canonical entry not resolved: {row}", flush=True)
                continue
            machines.append(str(row["machine"]))
    if not machines:
        print(json.dumps({"code": "NO_MACHINE_SELECTED"}))
        return 2

    if args.out_dir:
        run_dir = Path(args.out_dir)
        if not run_dir.is_absolute():
            run_dir = root / run_dir
    else:
        run_dir = BATCH_ROOT / run_stamp(args.platform)
    run_dir.mkdir(parents=True, exist_ok=True)
    ledger = Ledger(run_dir)

    started = time.time()
    for index, machine in enumerate(machines, 1):
        print(f"[{index}/{len(machines)}] {machine} ...", flush=True)
        record = build_one_machine(
            machine,
            run_dir=run_dir,
            platform=args.platform,
            sign=not args.no_sign,
            with_launcher=not args.no_launcher,
            reuse_objects=args.reuse_objects,
        )
        ledger.append(record)
        print(f"    {format_ledger_line(record)}", flush=True)

    summary = summarize(ledger.records)
    summary.update({
        "run_dir": run_dir.as_posix(),
        "platform": args.platform,
        "started_at": datetime.now().isoformat(timespec="seconds"),
        "duration_seconds": round(time.time() - started, 2),
    })
    if args.release:
        summary["release"] = prepare_release(run_dir, ledger.records)
    (run_dir / "summary.json").write_text(
        json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    print("")
    print(f"RUN {run_dir.as_posix()}")
    print(f"total={summary['total']} succeeded={summary['succeeded']} failed={summary['failed']}")
    for entry in summary["failed_machines"]:
        print(f"FAIL {entry['machine']}: {str(entry['reason']).splitlines()[0] if entry['reason'] else ''}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
