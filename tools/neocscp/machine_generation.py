"""Mechanical generation of the per-machine build artifacts (TEM-0238, pass 1).

Every machine of the target set gets its own generated artifacts, derived
mechanically from the sources of truth of the checkout:

  * ``vc++2017/{machine}.vcxproj`` - the preprocessor definitions of the
    target, the composition of the core sources (the device set of the
    machine) and the resource script;
  * ``src/vm/vm.h`` and the machine header it dispatches to - the device
    defaults of the machine (``USE_*_DEFAULT`` and friends);
  * ``src/config.h`` and ``src/config.cpp`` - the configuration translation
    unit of the core, resolved for the machine (the plain, branch free
    projection of the legacy conditional source).

The generated artifacts of a machine are:

  ``NeoCSCP/src/wasm/{machine}/src/config.h``
      the plain machine config header (the device set of the machine is
      carried by ``machine_devices.h``, which this header includes);
  ``NeoCSCP/src/wasm/{machine}/src/config.cpp``
      the plain machine config translation unit;
  ``NeoCSCP/src/wasm/{machine}/src/machine_devices.h``
      the device set of the machine: one macro per core device the own
      vcxproj of the machine compiles;
  ``NeoCSCP/src/wasm/{machine}/machine-generation-manifest.json``
      the build targets, the build options and the hashes of the artifacts.

Nothing in this module names a machine: the target set is the set of the
``vc++2017/*.vcxproj`` files, and every fact of a machine comes from its own
project file and from the core sources it selects.

The macro environment of a machine is not guessed: it is the macro table the
C preprocessor itself reports for the machine's definitions and the machine's
headers (``clang++ -dM -E``).  The conditional branches of the config sources
are then resolved with that table, so the projection is the one the compiler
would see.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Tuple

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    __package__ = "tools.neocscp"

from .canonical import Refusal
from .machine_plan import (
    GENERATED_CONFIG_DIR,
    PlanError,
    device_keys_of_sources,
    machine_defines,
    vcxproj_resources,
    vcxproj_sources,
)
from .menu.reassembly import ensure_menu_draft


# The platform environment of the generated config.  It is the environment of
# the port that consumes the artifact: no Windows, no Qt, no AGAR, no shared
# DLL, no Android.  The definitions of the machine come from its own vcxproj.
PLATFORM_UNDEFINES: Tuple[str, ...] = (
    "_USE_AGAR",
    "_USE_QT",
    "USE_SHARED_DLL",
    "__ANDROID__",
    "_WIN32",
)

COMPAT_INCLUDE = "NeoCSCP/platform/mac/compat/include"
OSD_PRELUDE = "NeoCSCP/platform/mac/compat/include/neo_mac_core_osd.h"

CONFIG_HEADER_NAME = "config.h"
CONFIG_SOURCE_NAME = "config.cpp"
DEVICE_HEADER_NAME = "machine_devices.h"
MANIFEST_NAME = "machine-generation-manifest.json"

# The device macro prefix.  The key of a device is its path under ``src/vm``
# without the extension (``mb8877``, ``x1/iobus``); the macro is the key in
# upper case with ``_`` as the separator.
DEVICE_MACRO_PREFIX = "NEO_MACHINE_DEVICE_"


def device_macro(key: str) -> str:
    """Return the macro that carries the presence of a core device."""
    return DEVICE_MACRO_PREFIX + re.sub(r"[^A-Za-z0-9]", "_", key).upper()


class GenerationError(Exception):
    """The artifacts of a machine could not be generated."""


# --------------------------------------------------------------------------
# the macro environment (the preprocessor's own report)
# --------------------------------------------------------------------------

_DEFINE_RE = re.compile(r"^#define\s+([A-Za-z_]\w*)(?:\([^)]*\))?(?:\s+(.*))?$")


def macro_environment(
    root: Path,
    defines: Sequence[str],
    probe_headers: Sequence[str],
    undefines: Sequence[str] = PLATFORM_UNDEFINES,
    compat_include: str = COMPAT_INCLUDE,
) -> Dict[str, str]:
    """Return the macro table the preprocessor sees for this environment.

    The table is the one ``clang++ -dM -E`` reports for the probe (the
    headers of the machine, with the machine's own definitions).  Nothing is
    inferred: the compiler decides which macros exist.
    """
    command = ["clang++", "-dM", "-E", "-x", "c++", "-"]
    for define in defines:
        command.append(define if define.startswith("-D") else f"-D{define}")
    for undefine in undefines:
        command.append(f"-U{undefine}")
    command += ["-I", "src", "-I", compat_include]
    command += ["-include", str(root / OSD_PRELUDE)]
    probe = "".join(f'#include "{header}"\n' for header in probe_headers)
    proc = subprocess.run(command, input=probe, capture_output=True, text=True)
    if proc.returncode != 0:
        raise GenerationError(
            "the macro environment of the machine could not be read: "
            + (proc.stderr.strip().splitlines() or ["(no output)"])[-1]
        )
    table: Dict[str, str] = {}
    for line in proc.stdout.splitlines():
        match = _DEFINE_RE.match(line)
        if match:
            table[match.group(1)] = (match.group(2) or "").strip()
    return table


# --------------------------------------------------------------------------
# the conditional resolver
# --------------------------------------------------------------------------

_DIRECTIVE_RE = re.compile(r"^(?P<indent>[ \t]*)#\s*(?P<kind>if|ifdef|ifndef|elif|else|endif)\b(?P<rest>.*)$")
_DEFINE_LINE_RE = re.compile(r"^[ \t]*#\s*define\s+(?P<name>[A-Za-z_]\w*)(?P<paren>\([^)]*\))?(?P<value>.*)$")
_UNDEF_LINE_RE = re.compile(r"^[ \t]*#\s*undef\s+(?P<name>[A-Za-z_]\w*)")
_INCLUDE_RE = re.compile(r'^[ \t]*#\s*include\s*"(?P<target>[^"]+)"')
_COMMENT_RE = re.compile(r"//.*$")


def _strip_comment(expression: str) -> str:
    return _COMMENT_RE.sub("", expression).strip()


def _macro_is_defined(macros: Dict[str, str], name: str) -> bool:
    return name in macros


def _macro_truth(macros: Dict[str, str], name: str) -> bool:
    """The truth of a macro used as a condition (an undefined one is false)."""
    if name not in macros:
        return False
    value = macros[name].strip()
    if value == "":
        return True
    try:
        return int(value, 0) != 0
    except ValueError:
        return True


def evaluate_condition(expression: str, macros: Dict[str, str]) -> bool:
    """Evaluate a preprocessor condition against the macro table.

    The supported grammar is the one the config sources of the core use:
    ``defined(X)``, ``!``, ``&&``, ``||``, parentheses, integer literals and
    macro names.
    """
    text = _strip_comment(expression)
    if not text:
        return False
    tokens = _tokenize(text)
    value, index = _parse_or(tokens, 0, macros)
    if index != len(tokens):
        raise GenerationError(f"unsupported preprocessor condition: {expression!r}")
    return value


def _tokenize(text: str) -> List[str]:
    pattern = re.compile(
        r"\s*(?:(?P<defined>defined)\s*(?:\(\s*(?P<paren_name>[A-Za-z_]\w*)\s*\)|(?P<bare_name>[A-Za-z_]\w*))"
        r"|(?P<name>[A-Za-z_]\w*)|(?P<number>0[xX][0-9a-fA-F]+|\d+)"
        r"|(?P<op>&&|\|\||!|\(|\)))"
    )
    tokens: List[str] = []
    position = 0
    while position < len(text):
        match = pattern.match(text, position)
        if not match:
            if text[position].isspace():
                position += 1
                continue
            raise GenerationError(f"unsupported preprocessor condition: {text!r}")
        position = match.end()
        if match.group("defined"):
            name = match.group("paren_name") or match.group("bare_name")
            tokens.append(f"defined:{name}")
        elif match.group("name"):
            tokens.append(f"name:{match.group('name')}")
        elif match.group("number"):
            tokens.append(f"number:{match.group('number')}")
        else:
            tokens.append(match.group("op"))
    return tokens


def _parse_or(tokens: List[str], index: int, macros: Dict[str, str]) -> Tuple[bool, int]:
    value, index = _parse_and(tokens, index, macros)
    while index < len(tokens) and tokens[index] == "||":
        right, index = _parse_and(tokens, index + 1, macros)
        value = value or right
    return value, index


def _parse_and(tokens: List[str], index: int, macros: Dict[str, str]) -> Tuple[bool, int]:
    value, index = _parse_unary(tokens, index, macros)
    while index < len(tokens) and tokens[index] == "&&":
        right, index = _parse_unary(tokens, index + 1, macros)
        value = value and right
    return value, index


def _parse_unary(tokens: List[str], index: int, macros: Dict[str, str]) -> Tuple[bool, int]:
    if index < len(tokens) and tokens[index] == "!":
        value, index = _parse_unary(tokens, index + 1, macros)
        return (not value), index
    return _parse_primary(tokens, index, macros)


def _parse_primary(tokens: List[str], index: int, macros: Dict[str, str]) -> Tuple[bool, int]:
    if index >= len(tokens):
        raise GenerationError("truncated preprocessor condition")
    token = tokens[index]
    if token == "(":
        value, index = _parse_or(tokens, index + 1, macros)
        if index >= len(tokens) or tokens[index] != ")":
            raise GenerationError("unbalanced parenthesis in a preprocessor condition")
        return value, index + 1
    if token.startswith("defined:"):
        return _macro_is_defined(macros, token[len("defined:"):]), index + 1
    if token.startswith("name:"):
        return _macro_truth(macros, token[len("name:"):]), index + 1
    if token.startswith("number:"):
        return int(token[len("number:"):], 0) != 0, index + 1
    raise GenerationError(f"unsupported preprocessor condition token: {token!r}")


def resolve_conditionals(
    text: str,
    macros: Dict[str, str],
    include_mapper=None,
) -> Tuple[str, Dict[str, object]]:
    """Return the branch free projection of a conditional source.

    The active branches are kept verbatim, the inactive ones are dropped and
    the conditional directives themselves disappear.  ``#define`` and
    ``#undef`` of the source are honoured while walking, so a condition sees
    the macros the source itself has introduced up to that point.
    """
    lines = text.splitlines(keepends=True)
    output: List[str] = []
    # Each entry: the condition was taken by this branch or not.
    stack: List[Dict[str, bool]] = []
    active = True
    dropped = 0
    kept = 0

    def region_active() -> bool:
        return all(frame["active"] for frame in stack)

    for line in lines:
        match = _DIRECTIVE_RE.match(line)
        if match:
            kind = match.group("kind")
            rest = match.group("rest")
            if kind in ("if", "ifdef", "ifndef"):
                if not region_active():
                    stack.append({"active": False, "taken": True})
                    dropped += 1
                    continue
                if kind == "ifdef":
                    taken = _macro_is_defined(macros, rest.strip())
                elif kind == "ifndef":
                    taken = not _macro_is_defined(macros, rest.strip())
                else:
                    taken = evaluate_condition(rest, macros)
                stack.append({"active": taken, "taken": taken})
                continue
            if kind == "elif":
                frame = stack[-1]
                if frame["taken"]:
                    frame["active"] = False
                    dropped += 1
                    continue
                parent_active = all(f["active"] for f in stack[:-1])
                if not parent_active:
                    frame["active"] = False
                    dropped += 1
                    continue
                taken = evaluate_condition(rest, macros)
                frame["active"] = taken
                frame["taken"] = frame["taken"] or taken
                continue
            if kind == "else":
                frame = stack[-1]
                parent_active = all(f["active"] for f in stack[:-1])
                frame["active"] = parent_active and not frame["taken"]
                frame["taken"] = True
                continue
            if kind == "endif":
                stack.pop()
                continue
        if not region_active():
            dropped += 1
            continue
        define = _DEFINE_LINE_RE.match(line)
        if define:
            name = define.group("name")
            if define.group("paren"):
                macros[name] = ""          # a function like macro
            else:
                macros[name] = define.group("value").strip()
            output.append(line)
            kept += 1
            continue
        undef = _UNDEF_LINE_RE.match(line)
        if undef:
            macros.pop(undef.group("name"), None)
            output.append(line)
            kept += 1
            continue
        include = _INCLUDE_RE.match(line)
        if include and include_mapper is not None:
            mapped = include_mapper(include.group("target"))
            if mapped is not None and mapped != include.group("target"):
                line = line.replace(f'"{include.group("target")}"', f'"{mapped}"')
        output.append(line)
        kept += 1

    if stack:
        raise GenerationError("the source ends inside an unterminated conditional")
    return "".join(output), {"kept_lines": kept, "dropped_lines": dropped}


# --------------------------------------------------------------------------
# the artifacts of a machine
# --------------------------------------------------------------------------

def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _relative_to_generated(target: Path, generated_dir: Path) -> str:
    import os.path

    return os.path.relpath(target, generated_dir).replace(os.sep, "/")


def render_device_header(keys: Sequence[str], machine: str) -> str:
    """Render the device set header of a machine."""
    lines = [
        "#pragma once",
        "// Generated by tools/neocscp/machine_generation.py (TEM-0238, pass 1).",
        "// The device set of the machine: the core devices that the own",
        "// vcxproj of the machine compiles.  The referencing side of the port",
        "// adapts through these macros; nothing here is machine specific data.",
        "",
    ]
    for key in keys:
        lines.append(f"#define {device_macro(key)} 1")
    lines.append(f"#define NEO_MACHINE_DEVICE_COUNT {len(keys)}")
    lines.append("")
    return "\n".join(lines)


def generate_machine(
    root: Path,
    machine: str,
    out_root: Path,
    compat_include: str = COMPAT_INCLUDE,
    include_base: Optional[Path] = None,
) -> Dict[str, object]:
    """Generate the artifacts of one machine.

    Returns the ledger record of the machine: ``status`` is ``success`` or
    ``failure`` and ``reason`` carries the concrete cause of a failure.
    """
    started = time.time()
    record: Dict[str, object] = {
        "machine": machine,
        "started_at": datetime.now().isoformat(timespec="seconds"),
    }
    try:
        defines = machine_defines(root, machine)
        sources = vcxproj_sources(root, machine)
        resources = vcxproj_resources(root, machine)
        vm_sources = [source for source in sources if source.startswith("src/vm/")]
        keys = device_keys_of_sources(vm_sources)
        provided = {key for key in keys}

        # The macro environment of the machine: the headers the config
        # sources see (the machine header through src/vm/vm.h) with the
        # machine's own definitions.
        environment = macro_environment(
            root,
            defines,
            probe_headers=("vm/vm.h", "fileio.h"),
            compat_include=compat_include,
        )
        device_name = environment.get("DEVICE_NAME", "")

        generated_dir = out_root / machine / "src"
        generated_dir.mkdir(parents=True, exist_ok=True)
        # The includes of the generated artifacts are relative to the place
        # the artifact belongs to (the canonical generated tree), so the
        # artifact is valid wherever it is copied from there.
        canonical_dir = root / GENERATED_CONFIG_DIR / machine / "src"
        base_dir = include_base if include_base is not None else canonical_dir

        # 1. the plain machine config header.
        legacy_header = (root / "src" / CONFIG_HEADER_NAME).read_bytes().decode("utf-8", errors="replace")
        header_macros = dict(environment)
        plain_header, header_stats = resolve_conditionals(
            legacy_header,
            header_macros,
            include_mapper=_header_include_mapper(root, base_dir),
        )
        device_header = render_device_header(keys, machine)
        plain_header = _inject_device_include(plain_header)

        # 2. the plain machine config translation unit.
        legacy_source = (root / "src" / CONFIG_SOURCE_NAME).read_bytes().decode("utf-8", errors="replace")
        source_macros = dict(header_macros)
        source_macros.update(header_macros)
        plain_source, source_stats = resolve_conditionals(
            legacy_source,
            source_macros,
            include_mapper=_source_include_mapper(root, base_dir),
        )

        artifacts = {
            f"src/{DEVICE_HEADER_NAME}": device_header.encode("utf-8"),
            f"src/{CONFIG_HEADER_NAME}": plain_header.encode("utf-8"),
            f"src/{CONFIG_SOURCE_NAME}": plain_source.encode("utf-8"),
        }
        manifest = {
            "schema": "neocscp-machine-generation/1",
            "machine": machine,
            "device_name": device_name,
            "config_name": environment.get("CONFIG_NAME", ""),
            "generated_at": datetime.now().isoformat(timespec="seconds"),
            "sources_of_truth": {
                "project": f"vc++2017/{machine}.vcxproj",
                "config_header": "src/config.h",
                "config_source": "src/config.cpp",
                "vm_dispatch": "src/vm/vm.h",
            },
            "build_targets": {
                "defines": list(defines),
                "core_source_count": len([s for s in sources if s.startswith("src/")]),
                "vm_sources": list(vm_sources),
                "resource_scripts": list(resources),
            },
            "build_options": {
                "platform_undefines": list(PLATFORM_UNDEFINES),
                "device_set": list(keys),
                "device_macros": {key: device_macro(key) for key in keys},
            },
            "projection": {
                "config_header": header_stats,
                "config_source": source_stats,
                "macro_count": len(environment),
            },
            "output_sha256": {name: _sha256(data) for name, data in artifacts.items()},
        }
        manifest_bytes = (json.dumps(manifest, indent=2, ensure_ascii=False, sort_keys=True) + "\n").encode("utf-8")
        artifacts[MANIFEST_NAME] = manifest_bytes

        for name, data in artifacts.items():
            path = out_root / machine / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)

        record.update({
            "status": "success",
            "device_name": device_name,
            "config_name": manifest["config_name"],
            "device_set": list(keys),
            "device_count": len(provided),
            "defines": list(defines),
            "artifacts": {
                name: {
                    "path": (out_root / machine / name).as_posix(),
                    "sha256": _sha256(data),
                }
                for name, data in artifacts.items()
            },
        })
    except Exception as exc:  # a machine that cannot be generated is recorded
        record.update({
            "status": "failure",
            "reason": f"{type(exc).__name__}: {exc}",
            "reason_type": type(exc).__name__,
        })
    record["duration_seconds"] = round(time.time() - started, 2)
    record["finished_at"] = datetime.now().isoformat(timespec="seconds")
    return record


def _header_include_mapper(root: Path, generated_dir: Path):
    def mapper(target: str) -> Optional[str]:
        if target == CONFIG_HEADER_NAME:
            return CONFIG_HEADER_NAME
        source = root / "src" / target
        if source.is_file():
            return _relative_to_generated(source, generated_dir)
        return None

    return mapper


def _source_include_mapper(root: Path, generated_dir: Path):
    def mapper(target: str) -> Optional[str]:
        if target == CONFIG_HEADER_NAME:
            return CONFIG_HEADER_NAME
        source = root / "src" / target
        if source.is_file():
            return _relative_to_generated(source, generated_dir)
        return None

    return mapper


def _inject_device_include(text: str) -> str:
    """Carry the device set of the machine in the generated config header."""
    newline = "\r\n" if "\r\n" in text else "\n"
    lines = text.splitlines(keepends=True)
    if lines and lines[0].strip() == "#pragma once":
        insert_at = 1
    else:
        lines.insert(0, "#pragma once" + newline)
        insert_at = 1
    block = [
        newline,
        "// The device set of the machine (TEM-0238, pass 1): the core devices" + newline,
        "// that the own vcxproj of the machine compiles." + newline,
        f'#include "{DEVICE_HEADER_NAME}"' + newline,
    ]
    lines[insert_at:insert_at] = block
    return "".join(lines)


# --------------------------------------------------------------------------
# the target set and the ledger
# --------------------------------------------------------------------------

def target_set(root: Path) -> List[str]:
    """The target set: every vcxproj of the checkout, in a stable order."""
    return sorted(project.stem for project in (root / "vc++2017").glob("*.vcxproj"))


class Ledger:
    """The incremental ledger of the generation run."""

    def __init__(self, run_dir: Path):
        self.run_dir = run_dir
        self.jsonl_path = run_dir / "pass1-ledger.jsonl"
        self.text_path = run_dir / "pass1-ledger.txt"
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
    status = "OK" if record.get("status") == "success" else "FAIL"
    detail = (f"{record.get('device_count', 0)} devices"
              if status == "OK"
              else str(record.get("reason", "")).splitlines()[0][:300])
    return f"{status}\t{record.get('machine')}\t{record.get('duration_seconds')}s\t{detail}"


def summarize(records: Sequence[Dict[str, object]]) -> Dict[str, object]:
    succeeded = [r for r in records if r.get("status") == "success"]
    failed = [r for r in records if r.get("status") != "success"]
    reasons: Dict[str, int] = {}
    for record in failed:
        reason = str(record.get("reason", "")).splitlines()[0][:200]
        reasons[reason] = reasons.get(reason, 0) + 1
    return {
        "total": len(records),
        "succeeded": len(succeeded),
        "failed": len(failed),
        "succeeded_machines": [r["machine"] for r in succeeded],
        "failed_machines": [{"machine": r["machine"], "reason": r.get("reason")} for r in failed],
        "reason_histogram": reasons,
    }


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=str(Path(__file__).resolve().parents[2]))
    parser.add_argument("--out-dir", default=str(GENERATED_CONFIG_DIR),
                        help="the root of the generated artifacts (default: NeoCSCP/src/wasm)")
    parser.add_argument("--run-dir", default=None,
                        help="the run directory of the ledger (default: MewMew/Staging/TEM-0238/evidence/pass1)")
    parser.add_argument("--machine", action="append", default=[],
                        help="machine to generate (repeatable; default: every target)")
    args = parser.parse_args(argv)

    root = Path(args.root).resolve()
    out_root = Path(args.out_dir)
    if not out_root.is_absolute():
        out_root = root / out_root
    if args.run_dir:
        run_dir = Path(args.run_dir)
        if not run_dir.is_absolute():
            run_dir = root / args.run_dir
    else:
        run_dir = root / "MewMew" / "Staging" / "TEM-0238" / "evidence" / "pass1"

    # The menu dataset is a build INPUT (TEM-0302): the single file of the
    # dataset is over the blob limit of the forge, so a checkout that was
    # made from the forge has the split parts and no dataset.  The dataset
    # is resolved HERE, before any generator reads it.
    try:
        dataset = ensure_menu_draft(root)
    except Refusal as refusal:
        print(json.dumps({"code": refusal.code, "note": refusal.detail}))
        return 2
    if dataset["action"] == "reassembled":
        print(f"menu dataset: reassembled from the split parts "
              f"({dataset['size']} bytes, sha256 {dataset['sha256']})")

    machines = list(args.machine) or target_set(root)

    run_dir.mkdir(parents=True, exist_ok=True)
    ledger = Ledger(run_dir)

    started = time.time()
    for index, machine in enumerate(machines, 1):
        print(f"[{index}/{len(machines)}] {machine} ...", flush=True)
        record = generate_machine(root, machine, out_root)
        ledger.append(record)
        print(f"    {format_ledger_line(record)}", flush=True)

    summary = summarize(ledger.records)
    summary.update({
        "run_dir": run_dir.as_posix(),
        "out_dir": out_root.as_posix(),
        "started_at": datetime.now().isoformat(timespec="seconds"),
        "duration_seconds": round(time.time() - started, 2),
        "targets": len(target_set(root)),
    })
    (run_dir / "pass1-summary.json").write_text(
        json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print("")
    print(f"RUN {run_dir.as_posix()}")
    print(f"total={summary['total']} succeeded={summary['succeeded']} failed={summary['failed']}")
    for entry in summary["failed_machines"]:
        print(f"FAIL {entry['machine']}: {str(entry['reason']).splitlines()[0] if entry['reason'] else ''}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
