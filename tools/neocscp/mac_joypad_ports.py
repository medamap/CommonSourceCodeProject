"""Derive the Mac assignment range from compiled guest joy-buffer consumers.

The OSD array size and USE_JOYSTICK_TYPE are not guest port counts. Evaluate
only selected core translation units and mechanically recognize their
literal indices, bounded loops, selectors and multi-tap bounds.
"""
import re
from pathlib import Path
from typing import Sequence
import subprocess

_BIND = re.compile(r"\b(\w+)\s*=\s*\w+->get_joy_buffer\s*\(")
_MARKER = re.compile(r'^#\s+(\d+)\s+"([^"]+)"')


def _source_body(text: str, root: Path, source: str) -> str:
    target = (root / source).resolve()
    active = False
    rows = []
    allowed = {source, str(target), "./" + source}
    for line in text.splitlines():
        m = _MARKER.match(line)
        if m:
            active = m[2] in allowed
        elif active:
            rows.append(line)
    return "\n".join(rows)


def _index_max(index: str, body: str):
    if index.isdigit():
        return int(index)
    if index.isidentifier():
        loops = re.findall(r"\bfor\s*\(\s*(?:int\s+)?" + index +
                           r"\s*=\s*0\s*;\s*" + index + r"\s*<\s*(\d+)\s*;", body)
        if loops:
            return max(map(int, loops)) - 1
        if re.search(r"\b" + index + r"\s*=\s*[^;]*\?\s*[01]\s*:\s*[01]\s*;", body):
            return 1
        if re.search(r"\b" + index + r"\s*=\s*\(\([^;]+\)\s*!=\s*0\)\s*;", body):
            return 1
        # Helper argument: every actual call must restrict it to 0 or 1.
        funcs = re.findall(r"\b(\w+)\s*\(\s*int\s+" + index + r"\s*\)\s*\{", body)
        for f in funcs:
            calls = [a.strip() for a in re.findall(r"\b" + f + r"\s*\(([^()]*)\)", body)
                     if a.strip() != "int " + index]
            if calls and all(a in ("0", "1") for a in calls):
                return max(map(int, calls))
    if re.fullmatch(r"\([^()]+&\s*0x40\)\s*>>\s*6", index):
        return 1
    if re.fullmatch(r"\([^()]+&\s*0x100\)\s*\?\s*0\s*:\s*1", index):
        return 1
    if index == "ch - 1" and re.search(r"case\s+2\s*:\s*case\s+3\s*:\s*int ch = addr - 1", body):
        return 1
    if index == "index - 1":
        m = re.search(r"if\s*\(\s*(\w+)\s*>\s*(\d+)\s*\)\s*\{\s*return[^}]*\}\s*index\s*=\s*\1\s*;", body)
        if m:
            return int(m[2]) - 1
    return None


def derive_mac_joypad_ports(root: Path, sources: Sequence[str], flags: Sequence[str]):
    count = 0
    unknown = []
    evidence = []
    for source in sources:
        if not source.startswith("src/vm/"):
            continue
        path = root / source
        raw = path.read_bytes().decode("utf-8", errors="replace")
        if not _BIND.search(raw):
            continue
        pre = subprocess.run(["clang++", *flags, "-E", source], cwd=root,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True)
        body = _source_body(pre.stdout.decode("utf-8", errors="replace"), root, source)
        for var in sorted(set(_BIND.findall(body))):
            matches = set(re.findall(r"\b" + var + r"\s*\[([^\]]+)\]", body))
            for match in sorted(matches):
                index = " ".join(match.split())
                n = _index_max(index, body)
                if n is None:
                    unknown.append((source, index))
                else:
                    count = max(count, n + 1)
                    line = next((i for i, s in enumerate(raw.splitlines(), 1)
                                 if re.search(r"\b" + var + r"\s*\[\s*" +
                                              re.escape(index) + r"\s*\]", s)), 0)
                    evidence.append(f"{source}:{line} {var}[{index}] <= {n}")
    # A future unrecognized consumer must not get an invented assignment.
    return (0 if unknown else count), evidence, unknown
