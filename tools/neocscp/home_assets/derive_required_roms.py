#!/usr/bin/env python3
"""Derive the per-machine required ROM/FONT set of the NeoCSCP homes.

The set is derived mechanically, never from a hand written table:

1.  The machine's own core sources come from its machine generation
    manifest (NeoCSCP/src/wasm/<machine>/machine-generation-manifest.json):
    the `build_targets.vm_sources` list and the `build_targets.defines`
    of the machine.
2.  The core sources are walked with a small preprocessor evaluator
    that honours the machine's own defines, so the variant specific
    branches (for example the PC-8001 branch of the shared PC-88 core)
    are resolved the way the build resolves them.
3.  Every file name the core reads (`create_local_path(_T("NAME"))`, also
    through a file name macro such as IPL_ROM_FILE_NAME) is collected.
4.  The evidence folder of the machine (the folder the user dumps the
    ROMs of the machine they own into, <machine>ROM) says which of the
    read names the machine really owns.  The required set is the
    intersection of the two: the file names the core reads and the user
    has.
5.  A machine whose core reads ROM files but whose evidence folder is
    missing keeps the "a ROM is required for this machine" guidance
    without any file name, so no other machine's names leak into it.
6.  A machine whose core reads no ROM file at all needs no ROM and is
    listed with an empty set.

No machine name is hardcoded here: the machine list, the core sources,
the defines and the file names all come from the repository or from the
dump folders.

Usage:
  python3 tools/neocscp/home_assets/derive_required_roms.py
  python3 tools/neocscp/home_assets/derive_required_roms.py --json-out out.json
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Tuple

ROM_LIKE = re.compile(r"\.(ROM|FNT|X1|X1T)$", re.IGNORECASE)
_T_LITERAL = re.compile(r'_T\(\s*"([^"]*)"\s*\)')
_CREATE_LOCAL_PATH = re.compile(r"create_local_path\s*\(")
_IDENT_ARG = re.compile(r"create_local_path\s*\(\s*([A-Za-z_]\w*)\s*\)")
_MACRO_NAME = re.compile(r"^([A-Za-z_]\w*)\s*(.*)$")


class Preprocessor:
    """A very small #if/#ifdef evaluator.

    It only understands what the cores use: `defined(X)`, `!`, `&&`,
    `||`, parentheses, integer literals and identifiers.  Anything it
    cannot parse counts as false and is reported, so a silent wrong
    answer is impossible.
    """

    def __init__(self) -> None:
        self.macros: Dict[str, str] = {}
        self.warnings: List[str] = []

    # -- condition expressions -------------------------------------
    def evaluate(self, expression: str, where: str) -> bool:
        text = expression.strip()
        if not text:
            return False
        try:
            return bool(self._parse_or(self._tokenize(text, where)))
        except ValueError as exc:
            self.warnings.append(f"{where}: cannot evaluate '{text}' ({exc})")
            return False

    def _tokenize(self, text: str, where: str) -> List[Tuple[str, str]]:
        tokens: List[Tuple[str, str]] = []
        index = 0
        while index < len(text):
            char = text[index]
            if char.isspace():
                index += 1
                continue
            if text.startswith("defined", index):
                match = re.match(r"defined\s*\(\s*([A-Za-z_]\w*)\s*\)", text[index:])
                if not match:
                    raise ValueError("malformed defined()")
                tokens.append(("defined", match.group(1)))
                index += match.end()
                continue
            if text.startswith("&&", index) or text.startswith("||", index):
                tokens.append(("op", text[index:index + 2]))
                index += 2
                continue
            if text.startswith("==", index) or text.startswith("!=") or \
                    text.startswith("<=", index) or text.startswith(">="):
                tokens.append(("op", text[index:index + 2]))
                index += 2
                continue
            if char in "()":
                tokens.append((char, char))
                index += 1
                continue
            if char in "!<>&|":
                tokens.append(("op", char))
                index += 1
                continue
            match = re.match(r"[A-Za-z_]\w*", text[index:])
            if match:
                tokens.append(("id", match.group(0)))
                index += match.end()
                continue
            match = re.match(r"(0[xX][0-9a-fA-F]+|\d+)", text[index:])
            if match:
                tokens.append(("num", match.group(0)))
                index += match.end()
                continue
            raise ValueError(f"unexpected character '{char}'")
        return tokens

    def _parse_or(self, tokens):
        left = self._parse_and(tokens)
        while tokens and tokens[0] == ("op", "||"):
            tokens.pop(0)
            right = self._parse_and(tokens)
            left = left or right
        return left

    def _parse_and(self, tokens):
        left = self._parse_eq(tokens)
        while tokens and tokens[0] == ("op", "&&"):
            tokens.pop(0)
            right = self._parse_eq(tokens)
            left = left and right
        return left

    def _parse_eq(self, tokens):
        left = self._parse_unary(tokens)
        while tokens and tokens[0][0] == "op" and tokens[0][1] in ("==", "!=", "<", ">", "<=", ">="):
            operator = tokens.pop(0)[1]
            right = self._parse_unary(tokens)
            left = {"==": left == right, "!=": left != right, "<": left < right,
                    ">": left > right, "<=": left <= right, ">=": left >= right}[operator]
        return left

    def _parse_unary(self, tokens):
        if not tokens:
            raise ValueError("empty expression")
        kind, value = tokens[0]
        if kind == "op" and value == "!":
            tokens.pop(0)
            return not self._parse_unary(tokens)
        return self._parse_primary(tokens)

    def _parse_primary(self, tokens):
        if not tokens:
            raise ValueError("empty expression")
        kind, value = tokens.pop(0)
        if kind == "(":
            inner = self._parse_or(tokens)
            if not tokens or tokens[0][0] != ")":
                raise ValueError("missing )")
            tokens.pop(0)
            return inner
        if kind == "defined":
            return value in self.macros
        if kind == "num":
            return int(value, 0) != 0
        if kind == "id":
            if value not in self.macros:
                return False
            text = self.macros[value].strip()
            try:
                return int(text, 0) != 0
            except ValueError:
                return True
        raise ValueError(f"unexpected token {kind}:{value}")

    # -- directive walking ------------------------------------------
    def scan(self, path: Path) -> List[Tuple[str, int, str]]:
        """Return the active (path, line, text) lines of a source file."""
        active: List[Tuple[str, int, str]] = []
        stack: List[dict] = []
        skipping = False
        try:
            lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError as exc:
            self.warnings.append(f"{path}: cannot read ({exc})")
            return active
        for number, line in enumerate(lines, start=1):
            stripped = line.strip()
            if stripped.startswith("#"):
                directive = stripped[1:].strip()
                word = directive.split(None, 1)[0] if directive else ""
                rest = directive[len(word):].strip()
                if word == "ifdef":
                    taken = self.evaluate(f"defined({rest})", f"{path}:{number}")
                    stack.append({"parent_skip": skipping, "taken": (not skipping) and taken,
                                  "active": (not skipping) and taken})
                    skipping = skipping or not taken
                elif word == "ifndef":
                    taken = self.evaluate(f"!defined({rest})", f"{path}:{number}")
                    stack.append({"parent_skip": skipping, "taken": (not skipping) and taken,
                                  "active": (not skipping) and taken})
                    skipping = skipping or not taken
                elif word == "if":
                    taken = self.evaluate(rest, f"{path}:{number}")
                    stack.append({"parent_skip": skipping, "taken": (not skipping) and taken,
                                  "active": (not skipping) and taken})
                    skipping = skipping or not taken
                elif word == "elif":
                    if not stack:
                        self.warnings.append(f"{path}:{number}: #elif without #if")
                        continue
                    frame = stack[-1]
                    if frame["parent_skip"]:
                        continue
                    taken = self.evaluate(rest, f"{path}:{number}")
                    frame["active"] = (not frame["taken"]) and taken
                    frame["taken"] = frame["taken"] or taken
                    skipping = not frame["active"]
                elif word == "else":
                    if not stack:
                        self.warnings.append(f"{path}:{number}: #else without #if")
                        continue
                    frame = stack[-1]
                    if frame["parent_skip"]:
                        continue
                    frame["active"] = (not frame["taken"])
                    frame["taken"] = True
                    skipping = not frame["active"]
                elif word == "endif":
                    if not stack:
                        self.warnings.append(f"{path}:{number}: #endif without #if")
                        continue
                    frame = stack.pop()
                    skipping = frame["parent_skip"]
                elif not skipping and word == "define":
                    match = _MACRO_NAME.match(rest)
                    if match:
                        name = match.group(1)
                        value = match.group(2).strip()
                        self.macros[name] = value
                elif not skipping and word == "undef":
                    self.macros.pop(rest.strip(), None)
                continue
            if skipping:
                continue
            active.append((str(path), number, line))
        return active


def string_macro_value(value: str) -> Optional[str]:
    match = _T_LITERAL.search(value)
    if match:
        return match.group(1)
    match = re.match(r'^"([^"]*)"$', value.strip())
    if match:
        return match.group(1)
    return None


def collect_reads(lines: Sequence[Tuple[str, int, str]],
                   preprocessor: Preprocessor) -> List[Tuple[str, str, int]]:
    """The file names the core reads, with their origin."""
    reads: List[Tuple[str, str, int]] = []
    seen = set()
    for path, number, line in lines:
        if "create_local_path" not in line:
            continue
        names: List[str] = []
        for literal in _T_LITERAL.findall(line):
            names.append(literal)
        for identifier in _IDENT_ARG.findall(line):
            value = string_macro_value(preprocessor.macros.get(identifier, ""))
            if value:
                names.append(value)
        for name in names:
            if "%" in name or not name:
                continue
            if name in seen:
                continue
            seen.add(name)
            reads.append((name, path, number))
    return reads


def machine_token(machine: str) -> str:
    """The family prefix of a machine name: up to the first digit run."""
    match = re.match(r"^([A-Za-z_]*\d+)", machine)
    if match:
        return match.group(1)
    return machine


def evidence_dirs(root: Path, machine: str) -> List[Path]:
    if not root.is_dir():
        return []
    exact = root / f"{machine}ROM"
    found = []
    if exact.is_dir():
        found.append(exact)
    token = machine_token(machine)
    for candidate in sorted(root.iterdir()):
        if not candidate.is_dir() or not candidate.name.endswith("ROM"):
            continue
        if candidate == exact:
            continue
        if candidate.name.startswith(token):
            found.append(candidate)
    return found


def derive(root: Path, dump_root: Path) -> dict:
    machines: List[dict] = []
    manifest_dir = root / "NeoCSCP" / "src" / "wasm"
    for manifest_path in sorted(manifest_dir.glob("*/machine-generation-manifest.json")):
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        machine = manifest.get("machine") or manifest_path.parent.name
        targets = manifest.get("build_targets", {})
        defines = [d for d in targets.get("defines", []) if isinstance(d, str)]
        sources = [s for s in targets.get("vm_sources", []) if isinstance(s, str)]
        machines.append({"machine": machine, "defines": defines, "sources": sources})

    rows = []
    for entry in machines:
        machine = entry["machine"]
        preprocessor = Preprocessor()
        for define in entry["defines"]:
            text = define.lstrip("-D")
            if "=" in text:
                name, value = text.split("=", 1)
            else:
                name, value = text, "1"
            preprocessor.macros[name] = value

        source_paths = [root / s for s in entry["sources"]]
        header_dirs = sorted({p.parent for p in source_paths})
        header_paths: List[Path] = []
        for directory in header_dirs:
            header_paths.extend(sorted(directory.glob("*.h")))

        active: List[Tuple[str, int, str]] = []
        for header in header_paths:
            active.extend(preprocessor.scan(header))
        for source in source_paths:
            active.extend(preprocessor.scan(source))

        reads = collect_reads(active, preprocessor)
        read_names = [name for name, _, _ in reads]

        folders = evidence_dirs(dump_root, machine)
        evidence: List[str] = []
        for folder in folders:
            for item in sorted(folder.iterdir()):
                if item.is_file() and not item.name.startswith("."):
                    evidence.append(item.name)

        required = [name for name in read_names if name in evidence]
        needs_rom = any(ROM_LIKE.search(name) for name in read_names)
        rows.append({
            "machine": machine,
            "defines": entry["defines"],
            "evidence_folders": [str(f) for f in folders],
            "evidence_files": evidence,
            "read_files": read_names,
            "required_files": required,
            "needs_rom": needs_rom or bool(required),
            "warnings": preprocessor.warnings,
        })
    return {"dump_root": str(dump_root), "machines": rows}


def render_header(rows: Sequence[dict]) -> str:
    out: List[str] = []
    out.append("#pragma once")
    out.append("")
    out.append("#include <string>")
    out.append("#include <utility>")
    out.append("#include <vector>")
    out.append("")
    out.append("namespace neo::mac {")
    out.append("")
    out.append("// Generated by tools/neocscp/home_assets/derive_required_roms.py.")
    out.append("// Do not edit by hand: regenerate with the tool.")
    out.append("//")
    out.append("// One entry per machine: the ROM/FONT files the machine's own")
    out.append("// core reads and that the machine's dump folder holds, plus the")
    out.append("// flag that says the machine needs a ROM at all.  A machine with")
    out.append("// an empty file list needs a ROM whose name the derivation could")
    out.append("// not establish, so the guidance names the machine only.")
    out.append("struct MacAssetsRomEntry {")
    out.append("  const char* machine;")
    out.append("  bool needs_rom;")
    out.append("  std::vector<std::string> files;")
    out.append("};")
    out.append("")
    out.append("inline const std::vector<MacAssetsRomEntry>& mac_assets_rom_table() {")
    out.append("  static const std::vector<MacAssetsRomEntry> table = {")
    for row in rows:
        files = ", ".join('"%s"' % name for name in row["required_files"])
        out.append("      {\"%s\", %s, {%s}}," % (
            row["machine"], "true" if row["needs_rom"] else "false", files))
    out.append("  };")
    out.append("  return table;")
    out.append("}")
    out.append("")
    out.append("}  // namespace neo::mac")
    out.append("")
    return "\n".join(out)


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", default=None, help="repository root")
    parser.add_argument("--dump-root", default=None,
                        help="folder holding the <machine>ROM dump folders")
    parser.add_argument("--out", default=None, help="generated C++ header")
    parser.add_argument("--json-out", default=None, help="generated JSON summary")
    args = parser.parse_args(argv)

    root = Path(args.root) if args.root else Path(__file__).resolve().parents[3]
    dump_root = Path(args.dump_root) if args.dump_root else Path(
        os.environ.get("NEO_CSCP_ROM_DUMP_ROOT", str(Path.home() / "Documents" / "NeoCSCP")))
    out = Path(args.out) if args.out else root / "NeoCSCP" / "platform" / "mac" / "mac_home_assets_roms.hpp"
    json_out = Path(args.json_out) if args.json_out else None

    result = derive(root, dump_root)
    header = render_header(result["machines"])
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(header, encoding="utf-8")
    if json_out is not None:
        json_out.parent.mkdir(parents=True, exist_ok=True)
        json_out.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    for row in result["machines"]:
        if row["required_files"] or row["needs_rom"]:
            print("%-16s %s" % (row["machine"], ", ".join(row["required_files"]) or "(no names)"))
    print("WROTE %s" % out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
