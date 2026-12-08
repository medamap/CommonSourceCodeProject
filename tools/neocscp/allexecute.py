"""The single entry point of the build pipeline (TEM-0244, TEM-0242).

`NeoCSCP/BuildBatch/build` calls this module.  With default arguments it
runs the whole pipeline unattended, in this order:

  1. **the generation** (pass 1): the generated artifacts of every target
     (the plain machine config, the device set of the machine, the build
     manifest) are derived mechanically from the sources of truth of the
     checkout, with its own ledger.  A machine that cannot be generated is
     recorded with its reason; the silent fallback to the legacy config is
     abolished (TEM-0238), so a failure is never a quiet substitution;
  2. **the precheck** (the frontend compile check of every machine): it is a
     processing step of the pipeline, its outputs go to the fixed place
     `NeoCSCP/BuildBatch/works/{platform}_{stamp}/precheck/`;
  3. **the build** (pass 2): the app bundle of every machine;
  4. **the ledgers**: `ledger.jsonl`, `ledger.txt` and `summary.json` of the
     run, in the work directory `NeoCSCP/BuildBatch/works/{platform}_{stamp}/`.

TEM-0242 (the boss of 2026-12-04/05): the artifact folder
`NeoCSCP/BuildBatch/{platform}_{yyyymmdd}/` holds ONLY the distribution
artifacts (the `{machine}.app` bundles, directly inside it, and the
`SHA256SUMS` of the bundles), so the folder can be zipped as it is.
Everything else (the generation output, the ledgers, the precheck output,
the per-machine intermediates) is written to
`NeoCSCP/BuildBatch/works/{platform}_{stamp}/`.  The stamp of a run is
`{platform}_{yyyymmdd-hhmmss}` (a hyphen between the date and the time) and
`--platform` is a required option (the eight identifiers of
`tools/neocscp/platforms.py`).

TEM-0263 (the boss of 2026-12-06 05:56): the artifact folder carries the
DATE ONLY -- `{platform}_{yyyymmdd}`, without the time -- so the artifacts of
one day and one platform live in one folder.  A rebuild of the same day
therefore lands in the SAME folder: the bundle of the machine is replaced by
the new build and `SHA256SUMS` is regenerated from the content of the folder.
The work directory keeps the time, so the runs of one day stay separated.

No step waits for a human: no interactive input, no manual glue.  A failed
machine is recorded with its reason and never stops the run.

The stage selection is open (`--machine`, `--all`, `--all-targets`); the
default (no machine is selected) is the whole pipeline over the whole target
set (the `vc++2017/*.vcxproj` files of the checkout).
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import time
from datetime import datetime
from pathlib import Path
from typing import Dict, List, Optional, Sequence

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    __package__ = "tools.neocscp"

from .batch_build import (
    ARTIFACT_CHECKSUMS,
    Ledger as BuildLedger,
    build_one_machine,
    canonical_machine_list,
    format_ledger_line,
    prepare_release,
    summarize as summarize_build,
    write_artifact_checksums,
)
from .canonical import Refusal
from .frontend_precheck import run_precheck
from .machine_generation import generate_machine, summarize as summarize_generation, target_set
from .machine_plan import GENERATED_CONFIG_DIR
from .platforms import (
    BUILDABLE_PLATFORMS,
    PLATFORMS,
    artifact_stamp,
    run_stamp,
)
from .signing_identity import (
    DEFAULT_IDENTITY_NAME,
    resolve_sign_identity,
    unlock_signing_keychain,
)

ROOT = Path(__file__).resolve().parents[2]
BATCH_ROOT = ROOT / "NeoCSCP" / "BuildBatch"

GENERATION_DIR = "generation"
GENERATION_LEDGER_JSONL = "generation-ledger.jsonl"
GENERATION_LEDGER_TEXT = "generation-ledger.txt"
GENERATION_SUMMARY_JSON = "generation-summary.json"


def format_generation_line(record: Dict[str, object]) -> str:
    status = "OK" if record.get("status") == "success" else "FAIL"
    detail = (f"{record.get('device_count', 0)} devices"
              if status == "OK"
              else str(record.get("reason", "")).splitlines()[0][:300])
    return f"{status}\t{record.get('machine')}\t{record.get('duration_seconds')}s\t{detail}"


class GenerationLedger:
    """The incremental ledger of the generation stage."""

    def __init__(self, run_dir: Path):
        self.run_dir = run_dir
        self.jsonl_path = run_dir / GENERATION_LEDGER_JSONL
        self.text_path = run_dir / GENERATION_LEDGER_TEXT
        self.records: List[Dict[str, object]] = []

    def append(self, record: Dict[str, object]) -> None:
        self.records.append(record)
        with self.jsonl_path.open("a", encoding="utf-8") as fp:
            fp.write(json.dumps(record, ensure_ascii=False, sort_keys=True) + "\n")
            fp.flush()
            os.fsync(fp.fileno())
        with self.text_path.open("a", encoding="utf-8") as fp:
            fp.write(format_generation_line(record) + "\n")
            fp.flush()
            os.fsync(fp.fileno())


def default_directories(platform: str, batch_root: Optional[Path] = None) -> Dict[str, Path]:
    """The two directories of a run (TEM-0263).

    The artifact folder carries the DATE ONLY (``{platform}_{yyyymmdd}``): the
    artifacts of one day and one platform live in one folder, so a rebuild of
    the same day lands in the same folder.  The work directory keeps the
    time (``{platform}_{yyyymmdd-hhmmss}``): the runs of one day stay
    separated from each other.
    """
    root = Path(batch_root) if batch_root is not None else BATCH_ROOT
    return {
        "artifact_dir": root / artifact_stamp(platform),
        "works_dir": root / "works" / run_stamp(platform),
    }


def select_machines(args: argparse.Namespace, root: Path) -> List[str]:
    """The machine set of the run.

    With no selection at all the whole target set of the checkout is taken
    (the ``vc++2017/*.vcxproj`` files).  Nothing names a machine.
    """
    machines: List[str] = list(args.machine)
    if args.all:
        for row in canonical_machine_list(root):
            if row["status"] != "resolved" or not row["machine"]:
                print(f"# canonical entry not resolved: {row}", flush=True)
                continue
            machines.append(str(row["machine"]))
    if args.all_targets:
        for machine in target_set(root):
            if machine not in machines:
                machines.append(machine)
    if not machines:
        machines = target_set(root)
    seen = set()
    ordered: List[str] = []
    for machine in machines:
        if machine not in seen:
            seen.add(machine)
            ordered.append(machine)
    return ordered


def _same_manifest(old_bytes: bytes, new_bytes: bytes) -> bool:
    """True when two manifests differ only in the timestamp of the run."""
    try:
        old = json.loads(old_bytes.decode("utf-8"))
        new = json.loads(new_bytes.decode("utf-8"))
    except (ValueError, UnicodeDecodeError):
        return False
    if not isinstance(old, dict) or not isinstance(new, dict):
        return False
    old.pop("generated_at", None)
    new.pop("generated_at", None)
    return old == new


def publish_artifacts(
    machine: str,
    generated_dir: Path,
    out_root: Path,
) -> Dict[str, str]:
    """Publish the generated artifacts of a machine into the canonical tree.

    The publication is idempotent: an artifact whose content did not change
    is not rewritten, so a repeated run of the pipeline does not churn the
    working tree.  The manifest carries the timestamp of the run, so an
    unchanged derivation keeps the manifest that is already there.
    """
    actions: Dict[str, str] = {}
    for path in sorted(generated_dir.rglob("*")):
        if not path.is_file():
            continue
        relative = path.relative_to(generated_dir)
        target = out_root / machine / relative
        new_bytes = path.read_bytes()
        if target.is_file():
            old_bytes = target.read_bytes()
            if old_bytes == new_bytes:
                actions[relative.as_posix()] = "unchanged"
                continue
            if relative.name == "machine-generation-manifest.json" and \
                    _same_manifest(old_bytes, new_bytes):
                actions[relative.as_posix()] = "unchanged"
                continue
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(new_bytes)
        actions[relative.as_posix()] = "written"
    return actions


def run_generation(
    root: Path,
    machines: Sequence[str],
    run_dir: Path,
    out_root: Optional[Path] = None,
    works_dir: Optional[Path] = None,
) -> Dict[str, object]:
    """Stage 1: the generation of the artifacts of every machine."""
    generation_dir = run_dir / GENERATION_DIR
    generation_dir.mkdir(parents=True, exist_ok=True)
    ledger = GenerationLedger(generation_dir)
    canonical = out_root or (root / GENERATED_CONFIG_DIR)
    staging = (works_dir or (run_dir / GENERATION_DIR)) / "artifacts"
    started_at = datetime.now().isoformat(timespec="seconds")
    started = time.time()
    for index, machine in enumerate(machines, 1):
        print(f"[generate {index}/{len(machines)}] {machine} ...", flush=True)
        record = generate_machine(root, machine, staging)
        if record.get("status") == "success":
            actions = publish_artifacts(machine, staging / machine, canonical)
            record["published"] = actions
            artifacts = record.get("artifacts") or {}
            for name, info in artifacts.items():
                info["path"] = (canonical / machine / name).as_posix()
        ledger.append(record)
        print(f"    {format_generation_line(record)}", flush=True)
    summary = summarize_generation(ledger.records)
    summary.update({
        "run_dir": generation_dir.as_posix(),
        "out_dir": canonical.as_posix(),
        "started_at": started_at,
        "duration_seconds": round(time.time() - started, 2),
        "targets": len(target_set(root)),
    })
    (generation_dir / GENERATION_SUMMARY_JSON).write_text(
        json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return summary


def run_freshness(root: Path, machines: Sequence[str], works_dir: Path) -> Dict[str, object]:
    """Stage 0: the freshness of the menu chains.

    The freshness is judged by the CONTENT of the files, never by the time
    of the files (a git checkout or a copy rolls the times back).

    A purely mechanical derivative (the generated menu code of the Mac
    version) is regenerated when it is stale.  The registered data carries
    an AI interpretation and is NEVER overwritten here: when its originals
    drift, the chain is stopped and the difference is reported, so the
    auditor decides.
    """
    from tools.neocscp.menu import freshness as menu_freshness

    report = {
        "menu": menu_freshness.menu_chain_freshness(root, machines),
        "i18n": menu_freshness.i18n_chain_freshness(root),
    }
    stale = report["menu"]["menu-code"]["state"] == "stale"
    if stale:
        regenerated = menu_freshness.regenerate_derivatives(root)
        report["regenerated"] = regenerated
        report["menu"] = menu_freshness.menu_chain_freshness(root, machines)
    report["stopped"] = bool(report["menu"]["stopped"])
    report["work_dir"] = works_dir.as_posix()
    (works_dir / "freshness.json").write_text(
        json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return report


def restore_menu_dataset(root: Path) -> Dict[str, object]:
    """The menu dataset of the checkout, restored from its split parts.

    The dataset is a build INPUT, not a product of the build: the single
    file of the dataset is over the blob limit of the forge, so a checkout
    that was made from the forge has the split parts and no dataset.  The
    rule is make-like: the dataset is produced from the parts when it is
    missing, and it is left alone when it is there.

    The rule runs BEFORE the freshness stage and before any generator reads
    the dataset, so the chain is judged on the dataset that is really
    there.  A dataset that cannot be restored (no parts, no manifest, or a
    part that does not match the manifest) is a refusal: the run stops and
    the difference is reported, so the auditor decides.
    """
    from tools.neocscp.menu import reassembly

    return reassembly.ensure_menu_draft(root)


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=str(ROOT))
    parser.add_argument("--platform", required=True, choices=list(PLATFORMS),
                        help="the platform of the run (required); one of: "
                             + ", ".join(PLATFORMS))
    parser.add_argument("--machine", action="append", default=[],
                        help="machine of the run (repeatable)")
    parser.add_argument("--all", action="store_true",
                        help="run every machine of the canonical list "
                             "(the 122 emulators of readme.txt)")
    parser.add_argument("--all-targets", action="store_true",
                        help="run every build target of the checkout (the vcxproj set); "
                             "this is the default when no machine is selected")
    parser.add_argument("--out-dir", default=None,
                        help="the artifact directory of the run (default: "
                             "NeoCSCP/BuildBatch/{platform}_{yyyymmdd}); it holds "
                             "the .app bundles and their SHA256SUMS")
    parser.add_argument("--works-dir", default=None,
                        help="the work directory of the run (default: "
                             "NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}); it holds "
                             "the ledgers, the generation output, the precheck output and "
                             "the per-machine intermediates")
    parser.add_argument("--release", action="store_true",
                        help="zip the artifact folder, write the checksums and the release note")
    parser.add_argument("--no-sign", action="store_true", help="do not sign the bundles")
    parser.add_argument(
        "--sign-identity",
        default=None,
        help="the code signing identity of the bundles (the common name of a "
             "certificate of the keychain). The default is the local "
             f"certificate '{DEFAULT_IDENTITY_NAME}' when it is in the "
             "keychain; without it the bundles are signed ad-hoc, and the "
             "ledger of the run says so.",
    )
    parser.add_argument("--no-launcher", action="store_true",
                        help="do not install the resident-app launcher")
    parser.add_argument("--reuse-objects", action="store_true")
    parser.add_argument("--skip-freshness", action="store_true",
                        help="do not run the freshness stage of the menu chains")
    parser.add_argument("--skip-generation", action="store_true",
                        help="do not run the generation stage (the artifacts have to exist)")
    parser.add_argument("--skip-precheck", action="store_true",
                        help="do not run the frontend precheck stage")
    parser.add_argument("--skip-build", action="store_true",
                        help="do not run the build stage")

    args = parser.parse_args(argv)
    root = Path(args.root).resolve()
    if args.platform not in BUILDABLE_PLATFORMS:
        print(json.dumps({"code": "UNSUPPORTED_PLATFORM", "platform": args.platform,
                          "buildable_platforms": list(BUILDABLE_PLATFORMS)}))
        return 2

    # The menu dataset is a build INPUT (TEM-0302): the single file of the
    # dataset is over the blob limit of the forge, so a checkout that was
    # made from the forge has the split parts and no dataset.  The dataset
    # is resolved HERE, before the freshness stage judges the chain and
    # before any generator reads it.
    try:
        dataset = restore_menu_dataset(root)
    except Refusal as refusal:
        print(json.dumps({"code": refusal.code, "note": refusal.detail}))
        return 2
    if dataset["action"] == "reassembled":
        print(f"menu dataset: reassembled from the split parts "
              f"({dataset['size']} bytes, sha256 {dataset['sha256']})")

    machines = select_machines(args, root)
    stamp = run_stamp(args.platform)
    directories = default_directories(args.platform)
    if args.out_dir:
        run_dir = Path(args.out_dir)
        if not run_dir.is_absolute():
            run_dir = root / run_dir
    else:
        run_dir = directories["artifact_dir"]
    if args.works_dir:
        works_dir = Path(args.works_dir)
        if not works_dir.is_absolute():
            works_dir = root / works_dir
    else:
        works_dir = directories["works_dir"]
    # TEM-0242: the artifact folder holds nothing but the .app bundles and
    # their checksum list, so a folder that holds something else is never
    # written into.  TEM-0263: the checksum list of the folder is allowed
    # (the folder is written into again by a rebuild of the same day).
    if run_dir.is_dir():
        foreign = sorted(path.name for path in run_dir.iterdir()
                         if not path.name.endswith(".app")
                         and path.name != ARTIFACT_CHECKSUMS)
        if foreign:
            print(json.dumps({"code": "ARTIFACT_DIR_NOT_CLEAN",
                              "artifact_dir": run_dir.as_posix(),
                              "entries": foreign}))
            return 2
    run_dir.mkdir(parents=True, exist_ok=True)
    works_dir.mkdir(parents=True, exist_ok=True)

    print(f"RUN {run_dir.as_posix()}")
    print(f"machines: {len(machines)}")
    print(f"works:    {works_dir.as_posix()}")
    started_at = datetime.now().isoformat(timespec="seconds")
    started = time.time()

    stages: Dict[str, object] = {}

    # stage 0: the freshness of the menu chains (the content hashes)
    if args.skip_freshness:
        print("[stage 0/5] freshness: skipped")
        stages["freshness"] = {"skipped": True}
    else:
        print("[stage 0/5] freshness ...")
        freshness = run_freshness(root, machines, works_dir)
        stages["freshness"] = freshness
        print(f"    menu sources: {freshness['menu']['sources']['state']}, "
              f"menu code: {freshness['menu']['menu-code']['state']}, "
              f"i18n actions: {freshness['i18n']['actions']['state']}")
        if freshness["stopped"]:
            # The registered data does not match its originals: the chain is
            # stopped and the difference is reported to the auditor.  The
            # registered data is NOT overwritten.
            for entry in freshness["menu"]["sources"]["drift"]:
                for difference in entry["differences"]:
                    print(f"    DRIFT {entry['machine']}: {difference}")
            print(json.dumps({"code": "MENU_DATA_DRIFT",
                              "note": ("the registered menu data does not match its "
                                       "originals; the chain is stopped and the "
                                       "difference is reported to the auditor")}))
            return 2

    # stage 1: the generation
    if args.skip_generation:
        print("[stage 1/5] generation: skipped")
        stages["generation"] = {"skipped": True}
    else:
        print("[stage 1/5] generation ...")
        stages["generation"] = run_generation(root, machines, works_dir, works_dir=works_dir)

    # stage 2: the frontend precheck
    if args.skip_precheck:
        print("[stage 2/5] precheck: skipped")
        stages["precheck"] = {"skipped": True}
    else:
        print("[stage 2/5] precheck ...")
        stages["precheck"] = run_precheck(root, machines, works_dir / "precheck")

    # stage 3: the build
    build_summary: Dict[str, object] = {"skipped": True}
    if args.skip_build:
        print("[stage 3/5] build: skipped")
    else:
        print("[stage 3/5] build ...")
        # TEM-0283: the signing identity of the run.  It is resolved ONCE,
        # before the first machine, so every bundle of the run is signed the
        # same way and the ledger of the run can say which identity it was.
        signing = resolve_sign_identity(args.sign_identity)
        if not signing.get("found") and signing.get("mode") == "missing":
            # An explicitly requested identity that is not in the keychain is
            # a refusal: the run must not sign with something else.
            print(json.dumps({"code": "SIGNING_IDENTITY_MISSING",
                              "requested": signing.get("requested"),
                              "note": signing.get("note")}))
            return 2
        sign_identity = signing.get("identity")
        # TEM-0283: the ad-hoc fallback is allowed for the DEFAULT local
        # certificate only (a keychain that is locked at build time must not
        # break the build).  An identity the user asked for explicitly is
        # never silently replaced.
        fallback_to_adhoc = (signing.get("requested") is None
                              and signing.get("mode") == "certificate")
        if args.no_sign:
            print("signing: skipped (--no-sign)")
            signing = {
                "requested": signing.get("requested"),
                "identity": None,
                "sha1": None,
                "mode": "none",
                "found": False,
                "note": "not signed (--no-sign)",
            }
        else:
            # TEM-0283 Supplement 2: unlock the dedicated signing keychain
            # before signing when both the keychain and password file exist.
            if signing.get("mode") == "certificate":
                unlock = unlock_signing_keychain()
                if unlock.get("attempted") and not unlock.get("unlocked"):
                    sign_identity = "-"
                    signing = dict(signing)
                    signing["mode"] = "adhoc"
                    signing["identity"] = "-"
                    signing["note"] = (
                        "failed to unlock the signing keychain; "
                        "the bundles are signed ad-hoc instead"
                    )
            print(f"signing: {signing.get('note')}")
        ledger = BuildLedger(works_dir)
        build_started_at = datetime.now().isoformat(timespec="seconds")
        build_started = time.time()
        for index, machine in enumerate(machines, 1):
            print(f"[build {index}/{len(machines)}] {machine} ...", flush=True)
            record = build_one_machine(
                machine,
                artifact_dir=run_dir,
                works_dir=works_dir,
                platform=args.platform,
                sign=not args.no_sign,
                identity=sign_identity,
                signing=signing,
                fallback_to_adhoc=fallback_to_adhoc,
                with_launcher=not args.no_launcher,
                reuse_objects=args.reuse_objects,
            )
            ledger.append(record)
            print(f"    {format_ledger_line(record)}", flush=True)
        build_summary = summarize_build(ledger.records)
        build_summary.update({
            "artifact_dir": run_dir.as_posix(),
            "works_dir": works_dir.as_posix(),
            "platform": args.platform,
            "started_at": build_started_at,
            "duration_seconds": round(time.time() - build_started, 2),
            # TEM-0283: the signing decision of the run, in the summary of
            # the run as well as in the ledger line of every machine.
            "signing": signing,
        })
        # TEM-0263: the checksum list of the artifact folder is regenerated
        # from the current content of the folder, so a rebuild of the same day
        # updates it.
        build_summary["artifact_checksums"] = write_artifact_checksums(run_dir)
        print(f"checksums: {build_summary['artifact_checksums']['checksum_file']}")
        if args.release:
            build_summary["release"] = prepare_release(
                artifact_dir=run_dir,
                records=ledger.records,
                works_dir=works_dir,
                release_root=run_dir.parent,
                run_name=run_dir.name,
            )
    stages["build"] = build_summary

    # stage 4: the ledgers of the run (they live in the work directory)
    summary: Dict[str, object] = {
        "schema": "neocscp-allexecute/2",
        "artifact_dir": run_dir.as_posix(),
        "works_dir": works_dir.as_posix(),
        "platform": args.platform,
        "stamp": run_dir.name,
        "artifact_stamp": artifact_stamp(args.platform),
        "works_stamp": stamp,
        "machines": list(machines),
        "machine_count": len(machines),
        "started_at": started_at,
        "duration_seconds": round(time.time() - started, 2),
        "stages": stages,
    }
    if not args.skip_build:
        summary.update({
            "total": build_summary.get("total"),
            "succeeded": build_summary.get("succeeded"),
            "failed": build_summary.get("failed"),
            "succeeded_machines": build_summary.get("succeeded_machines"),
            "failed_machines": build_summary.get("failed_machines"),
            "reason_histogram": build_summary.get("reason_histogram"),
        })
        if args.release:
            summary["release"] = build_summary.get("release")
    (works_dir / "summary.json").write_text(
        json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    print("")
    print(f"RUN {run_dir.as_posix()}")
    if not args.skip_build:
        print(f"total={summary.get('total')} succeeded={summary.get('succeeded')} "
              f"failed={summary.get('failed')}")
        for entry in summary.get("failed_machines") or []:
            reason = str(entry.get("reason") or "").splitlines()
            print(f"FAIL {entry.get('machine')}: {reason[0] if reason else ''}")
    generation = stages.get("generation") or {}
    if not generation.get("skipped"):
        print(f"generation: total={generation.get('total')} "
              f"succeeded={generation.get('succeeded')} failed={generation.get('failed')}")
    precheck = stages.get("precheck") or {}
    if not precheck.get("skipped"):
        print(f"precheck:   total={precheck.get('total')} "
              f"succeeded={precheck.get('succeeded')} failed={precheck.get('failed')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
