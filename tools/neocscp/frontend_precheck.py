"""The frontend precheck of the target set (TEM-0244, stage 2 of the pipeline).

The precheck compiles **only the frontend** of every machine, in the
environment of that machine, and reports the compile errors.  It is the fast
form of the pass 2 measurement: the frontend is the part of the port that
adapts per machine (the definitions of the machine, the device set of the
machine, the generated config of the machine), so a machine whose frontend
does not compile cannot produce a bundle.

The precheck is a processing step of the build pipeline, not a throwaway
script: the outputs of a run go to a fixed place

    NeoCSCP/BuildBatch/works/{platform}_{stamp}/precheck/
        precheck-ledger.jsonl     the per machine records (appended)
        precheck-ledger.txt       the human readable form of the same
        precheck-summary.json     the summary of the precheck
        logs/{machine}.log        the compiler output of the machine
        obj/{machine}/*.o         the object files of the machine

The place follows the convention of the output layout of the BuildBatch
(`works/{platform}_{timestamp}/` holds the intermediates of a run), so it does
not collide with the artifacts folder of a run.

Nothing here names a machine: the target set is the set of the
`vc++2017/*.vcxproj` files of the checkout, and every fact of a machine comes
from its own project file (through the machine plan).
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path
from typing import Dict, List, Optional, Sequence

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    __package__ = "tools.neocscp"

from .mac_app_bundle import (
    MAC_COMPAT_INCLUDE,
    MAC_MM_SOURCES,
    MAC_NEO_SOURCES,
    frontend_compile_flags,
)
from .machine_generation import target_set
from .machine_plan import PlanError, build_machine_plan

ROOT = Path(__file__).resolve().parents[2]

# The flags of the frontend compilation of a machine.  They are the flags of
# the frontend of the driver (`frontend_compile_flags`), plus the include
# paths of the port and of the core.
BASE_FLAGS: Sequence[str] = (
    "clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
    "-INeoCSCP/include", "-INeoCSCP", "-INeoCSCP/render", "-INeoCSCP/platform/mac",
    "-Isrc", f"-I{MAC_COMPAT_INCLUDE}",
)

LEDGER_JSONL = "precheck-ledger.jsonl"
LEDGER_TEXT = "precheck-ledger.txt"
SUMMARY_JSON = "precheck-summary.json"
LOG_DIR = "logs"
OBJ_DIR = "obj"


def precheck_flags(plan) -> List[str]:
    """Return the compile flags of the frontend of a machine."""
    flags = list(BASE_FLAGS)
    if plan.config is not None and plan.config.include_dir:
        flags.append(f"-I{plan.config.include_dir}")
    flags += list(plan.bridge_defines)
    flags += list(plan.undefines)
    flags += list(frontend_compile_flags(plan))
    return flags


def precheck_machine(root: Path, machine: str, work_dir: Path) -> Dict[str, object]:
    """Compile the frontend of one machine and return its record.

    A machine that cannot be prechecked is recorded with its reason; the
    failure never stops the run.
    """
    started = time.time()
    record: Dict[str, object] = {
        "machine": machine,
        "started_at": datetime.now().isoformat(timespec="seconds"),
    }
    log_lines: List[str] = []
    try:
        plan = build_machine_plan(root, machine, MAC_NEO_SOURCES, MAC_MM_SOURCES)
        flags = precheck_flags(plan)
        obj_dir = work_dir / OBJ_DIR / machine
        obj_dir.mkdir(parents=True, exist_ok=True)
        errors: List[str] = []
        compiled: List[str] = []
        for source in plan.frontend_sources:
            target = obj_dir / (Path(source).stem + ".o")
            command = [*flags, "-c", source, "-o", str(target)]
            log_lines.append("+ " + " ".join(command))
            proc = subprocess.run(command, cwd=root, capture_output=True, text=True)
            if proc.stderr:
                log_lines.append(proc.stderr.rstrip())
            if proc.returncode != 0:
                for line in proc.stderr.splitlines():
                    if "error:" in line:
                        errors.append(line.strip())
            else:
                compiled.append(source)
        record.update({
            "status": "success" if not errors else "failure",
            "errors": errors,
            "error_count": len(errors),
            "compiled_sources": compiled,
            "excluded_sources": sorted(plan.frontend_excluded),
        })
    except PlanError as exc:
        # A machine without a plan (its generated artifacts are missing) is a
        # reasoned failure, never a quiet substitution.
        record.update({
            "status": "failure",
            "errors": [f"PlanError: {exc}"],
            "error_count": 1,
            "reason_type": "PlanError",
        })
    except Exception as exc:  # a failed machine never stops the run
        record.update({
            "status": "failure",
            "errors": [f"{type(exc).__name__}: {exc}"],
            "error_count": 1,
            "reason_type": type(exc).__name__,
        })
    record["duration_seconds"] = round(time.time() - started, 2)
    record["finished_at"] = datetime.now().isoformat(timespec="seconds")
    log_path = work_dir / LOG_DIR / f"{machine}.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)
    log_path.write_text("\n".join(log_lines) + "\n", encoding="utf-8")
    record["log"] = log_path.as_posix()
    return record


def format_ledger_line(record: Dict[str, object]) -> str:
    status = "OK" if record.get("status") == "success" else "FAIL"
    if status == "OK":
        detail = f"{len(record.get('compiled_sources', []))} sources"
    else:
        errors = record.get("errors") or []
        detail = str(errors[0])[:300] if errors else ""
    return f"{status}\t{record.get('machine')}\t{record.get('duration_seconds')}s\t{detail}"


class PrecheckLedger:
    """The incremental ledger of the precheck (machine readable and human readable)."""

    def __init__(self, work_dir: Path):
        self.work_dir = work_dir
        self.jsonl_path = work_dir / LEDGER_JSONL
        self.text_path = work_dir / LEDGER_TEXT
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


def summarize(records: Sequence[Dict[str, object]]) -> Dict[str, object]:
    succeeded = [r for r in records if r.get("status") == "success"]
    failed = [r for r in records if r.get("status") != "success"]
    reasons: Dict[str, int] = {}
    for record in failed:
        errors = record.get("errors") or []
        reason = str(errors[0] if errors else "").splitlines()[0][:200]
        reasons[reason] = reasons.get(reason, 0) + 1
    return {
        "total": len(records),
        "succeeded": len(succeeded),
        "failed": len(failed),
        "succeeded_machines": [r["machine"] for r in succeeded],
        "failed_machines": [{"machine": r["machine"],
                              "reason": (r.get("errors") or [""])[0]}
                             for r in failed],
        "reason_histogram": reasons,
    }


def run_precheck(
    root: Path,
    machines: Sequence[str],
    work_dir: Path,
    verbose: bool = True,
) -> Dict[str, object]:
    """Run the precheck over the machines and return its summary.

    The ledger is appended after every machine, so an interrupted run keeps
    the machines that are already done.
    """
    work_dir.mkdir(parents=True, exist_ok=True)
    ledger = PrecheckLedger(work_dir)
    started = time.time()
    for index, machine in enumerate(machines, 1):
        if verbose:
            print(f"[precheck {index}/{len(machines)}] {machine} ...", flush=True)
        record = precheck_machine(root, machine, work_dir)
        ledger.append(record)
        if verbose:
            print(f"    {format_ledger_line(record)}", flush=True)
    summary = summarize(ledger.records)
    summary.update({
        "work_dir": work_dir.as_posix(),
        "started_at": datetime.now().isoformat(timespec="seconds"),
        "duration_seconds": round(time.time() - started, 2),
    })
    (work_dir / SUMMARY_JSON).write_text(
        json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return summary


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=str(ROOT))
    parser.add_argument("--work-dir", default=None,
                        help="the output directory of the precheck "
                             "(default: NeoCSCP/BuildBatch/works/precheck)")
    parser.add_argument("--machine", action="append", default=[],
                        help="machine to precheck (repeatable; default: every target)")
    args = parser.parse_args(argv)

    root = Path(args.root).resolve()
    if args.work_dir:
        work_dir = Path(args.work_dir)
        if not work_dir.is_absolute():
            work_dir = root / work_dir
    else:
        work_dir = root / "NeoCSCP" / "BuildBatch" / "works" / "precheck"
    machines = list(args.machine) or target_set(root)
    summary = run_precheck(root, machines, work_dir)
    print("")
    print(f"PRECHECK {work_dir.as_posix()}")
    print(f"total={summary['total']} succeeded={summary['succeeded']} failed={summary['failed']}")
    for entry in summary["failed_machines"]:
        print(f"FAIL {entry['machine']}: {entry['reason']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
