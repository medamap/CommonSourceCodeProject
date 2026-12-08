#!/usr/bin/env python3
"""Mechanical extraction of the per-machine menu data of every target.

The dataset of this generator is the *per machine* menu of the NeoCSCP Mac
version: `persistent/menu-data/{machine}.json`.  The rehearsal of 2026-12-05
(`persistent/menu-data/README.md`) registered two machines by hand and
established the format; this generator produces the same shape for every
target of the checkout.

The derivation is the formula of the rehearsal, applied mechanically:

    (Win .rc base - Windows-specific) + Android-derived additions
                                              + Mac platform layer

The three sources of a machine are read-only:

  * `src/res/{rc}` -- the `IDR_MENU1` menu of the Windows version.  It is
    the base: it owns the labels, the canonical command IDs and the order;
  * `src/Android/menu/{machine}.cpp` -- the menu the Android author wrote
    by hand for this machine.  It contributes the items the `.rc` does not
    have (the NeoCSCP additions), it tells which `.rc` items the Android
    menu dropped, and it disambiguates the `.rc` labels that are not
    unique among their siblings;
  * `persistent/menu/draft-v7/menu-draft.json` -- the `mac_product_menu`
    section, the machine independent Mac platform layer, which is appended
    as the `{platform}` popup.

Every source is hashed before it is read, and the hash is written into the
`sources` block of the registered data, so a change of an original is
observable as a difference of that block (`--verify-sources`).

The rules of the extraction (the numbers are the sections of the report of
the ticket):

  R1  The base is the `IDR_MENU1` menu of the `.rc`.  The separators of
      the Win32 menu are layout, not commands: they are not carried over.
  R2  The Windows specific items are removed from *both* sources: the
      Direct2D / Direct3D / DirectInput / DWM renderers, the vsync and the
      status bar of the Win32 host (J5 puts the two border line ones on
      the removal side) and the Win32 window modes of the screen popup
      (J4).  The removed items are listed in `removed_windows_specific`.
  R3  The two sources are matched item by item: by the canonical command
      ID, and by the caption with its parenthetical suffix stripped
      (`"MZ-1E05 (FD I/F)"` and `"MZ-1E05"` are the same item).  Popups
      are matched by their label and by the commands they hold.
  R4  The `.rc` owns the caption and the command ID of a matched item
      (J1, J2); the Android caption and command ID are recorded in the
      note of the item.
  R5  The `.rc` owns the order (J2); the items the Android menu adds are
      placed where the Android menu has them, relative to the items both
      menus have.
  R6  The caption of a popup is the caption of the `.rc`; when that
      caption is not unique among its siblings, the caption of the Android
      menu is used, because the `.rc` caption cannot tell the two apart.
  R7  The Mac platform layer is the subtree of `mac-menu-node:platform-root`
      of the shared dataset, appended as the `{platform}` popup.
  R8  The registered data carries the SHA-256 of every original and the
      line the menu block of the `.rc` starts on.

Usage:

    python3 tools/neocscp/menu/extract_per_machine_menu.py --all
    python3 tools/neocscp/menu/extract_per_machine_menu.py --machine pc8801ma
    python3 tools/neocscp/menu/extract_per_machine_menu.py --diff --all
    python3 tools/neocscp/menu/extract_per_machine_menu.py --verify-sources --all
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import re
import sys

REPO = pathlib.Path(__file__).resolve().parents[3]
DATA_DIR = pathlib.Path("persistent/menu-data")
DRAFT = pathlib.Path("persistent/menu/draft-v7/menu-draft.json")
PROJECT_DIR = pathlib.Path("vc++2017")
RC_DIR = pathlib.Path("src/res")
ANDROID_DIR = pathlib.Path("src/Android/menu")
RESOURCE_H = pathlib.Path("src/res/resource.h")

SCHEMA = "cscp.menu-rehearsal/v1"

# The Windows specific items (R2).  They are the items of the Windows
# version that carry a Windows only concept: the Direct2D / Direct3D /
# DirectInput / DWM renderers, the vsync and the status bar of the Win32
# host, and the Win32 window modes of the screen popup.
WINDOWS_HOST_COMMANDS = (
    "ID_HOST_USE_D2D1",
    "ID_HOST_USE_D3D9",
    "ID_HOST_WAIT_VSYNC",
    "ID_HOST_USE_DINPUT",
    "ID_HOST_DISABLE_DWM",
    "ID_HOST_SHOW_STATUS_BAR",
)

WINDOWS_SCREEN_COMMANDS = (
    "ID_SCREEN_WINDOW",
    "ID_SCREEN_FULLSCREEN",
    "ID_SCREEN_WINDOW_STRETCH",
    "ID_SCREEN_WINDOW_ASPECT",
    "ID_SCREEN_FULLSCREEN_DOTBYDOT",
    "ID_SCREEN_FULLSCREEN_STRETCH",
    "ID_SCREEN_FULLSCREEN_ASPECT",
    "ID_SCREEN_FULLSCREEN_FILL",
)

WINDOWS_COMMAND_ORDER = WINDOWS_HOST_COMMANDS + WINDOWS_SCREEN_COMMANDS
WINDOWS_COMMANDS = frozenset(WINDOWS_COMMAND_ORDER)

# The two items of the border line of J5: the concept is portable, but
# the original puts them in the Win32 tail block, so the rehearsal removed
# them.  The note of the registered data says so.
BORDERLINE_COMMANDS = frozenset(("ID_HOST_WAIT_VSYNC", "ID_HOST_SHOW_STATUS_BAR"))

# The Android menu names of the targets whose name differs from the name
# of the vc++2017 project.  The Android side names the FM-R30 i86 target
# `fmr30_i186` (androidstudio/buildbatch/models/models.csv).
ANDROID_ALIASES = {
    "fmr30_i86": "fmr30_i186",
}

# The score of a pairing of a `.rc` item with an Android item.  Zero means
# "not the same item".
SCORE_CAPTION = 100
SCORE_COMMAND = 95
SCORE_VARIANT = 70
SCORE_COMMAND_SET = 60
SCORE_LABEL_SET = 40
MATCH_FLOOR = 35

# The machines the rehearsal registered by hand.  The practice of the
# rehearsal on these two machines is the practice of the rehearsal; the
# extractor applies it everywhere.
REHEARSAL_MACHINES = frozenset(("pc8801ma", "mz700"))

# The judgments of the extraction that the rehearsal README (J1 to J6) does
# not cover.  A machine that needs one of them is marked provisional in its
# registered data, so the auditor can find it.
# The machines the rehearsal registered by hand.  The practice of the
# rehearsal on these two machines is the practice of the rehearsal; the
# extractor applies it everywhere.
REHEARSAL_MACHINES = frozenset(("pc8801ma", "mz700"))

# The judgments of the extraction that the rehearsal README (J1 to J6)
# does not cover.  A machine that needs one of them is marked provisional
# in its registered data, so the auditor can find it.
PROVISIONAL_RULES = {
    "ambiguous-rc-label": (
        "the .rc caption of the popup is not unique among its siblings, so "
        "the .rc caption cannot tell the popups apart and the caption of "
        "the Android menu is used"
    ),
    "no-android-source": (
        "the Android side has no menu for this target, so the NeoCSCP "
        "additions cannot be derived from the sources"
    ),
}

# The judgments that the rehearsal README already covers.  They are
# recorded in the report, but they are not a reason to mark a machine
# provisional.
COVERED_RULES = {
    "popup-renamed": (
        "the Android menu names the popup differently; the .rc caption is "
        "kept as the canonical one (J1)"
    ),
    "popup-without-android": (
        "the .rc has a popup the Android menu does not have; the .rc popup "
        "and its items are kept (J2, J3)"
    ),
    "ambiguous-rc-label": (
        "the .rc caption of the popup is not unique among its siblings, so "
        "the caption of the Android menu is used (the practice of the "
        "rehearsal on pc8801ma and mz700)"
    ),
    "item-without-android": (
        "the .rc has an item the Android menu does not have; the .rc item "
        "is kept (J2, J3)"
    ),
    "android-id-remap": (
        "the Android menu uses another command ID for the item; the .rc "
        "command ID is the canonical one (J1)"
    ),
}


# --------------------------------------------------------------------------
# the sources of a machine
# --------------------------------------------------------------------------


def sha256(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def targets() -> list[str]:
    """The build targets of the checkout, the set `--all-targets` covers."""
    return sorted(
        path.name[: -len(".vcxproj")]
        for path in (REPO / PROJECT_DIR).glob("*.vcxproj")
    )


def rc_source(target: str) -> str:
    """The `.rc` of a target, from the resource compile of its project."""
    project = (REPO / PROJECT_DIR / f"{target}.vcxproj").read_text(
        encoding="utf-8", errors="replace"
    )
    found = re.search(r'ResourceCompile Include="\.\.\\src\\res\\([^"]+)"', project)
    if not found:
        raise ValueError(f"{target}: the project has no resource compile")
    return f"src/res/{found.group(1)}"


def android_source(target: str) -> str | None:
    """The Android menu of a target, when the Android side has one."""
    name = ANDROID_ALIASES.get(target, target)
    path = f"src/Android/menu/{name}.cpp"
    if (REPO / path).exists():
        return path
    return None


# --------------------------------------------------------------------------
# the .rc (the Windows version, the base of the derivation)
# --------------------------------------------------------------------------


class RcNode:
    """A node of the menu of the Windows version."""

    __slots__ = ("kind", "label", "command", "grayed", "children", "windows_removed")

    def __init__(self, kind: str, label: str, command: str = "", grayed: bool = False):
        self.kind = kind
        self.label = label
        self.command = command
        self.grayed = grayed
        self.children: list["RcNode"] = []
        # The number of Windows specific items removed below this node.
        self.windows_removed = 0

    def descendants(self) -> list["RcNode"]:
        out: list[RcNode] = []
        for child in self.children:
            out.append(child)
            out.extend(child.descendants())
        return out

    def command_ids(self) -> set[str]:
        return {node.command for node in self.descendants() if node.command}

    def labels(self) -> set[str]:
        return {node.label for node in self.descendants()}


RC_POPUP = re.compile(r'^POPUP\s+"(.*)"\s*(?:,\s*GRAYED)?\s*$')
# The comma between the caption and the command ID is optional in the
# originals: some of them write `MENUITEM "Boot mode"   ID_VM_BOOT_MODE0`.
RC_ITEM = re.compile(r'^MENUITEM\s+"(.*)"\s*,?\s*([A-Za-z_][A-Za-z_0-9]*)\s*(.*)$')


def parse_rc(path: pathlib.Path) -> tuple[list[RcNode], int]:
    """Parse the `IDR_MENU1` menu of a `.rc` file.

    Returns the top level popups and the line the menu block starts on.
    """
    text = (REPO / path).read_text(encoding="utf-8", errors="replace")
    lines = text.split("\n")
    start = 0
    for index, line in enumerate(lines):
        if line.strip().startswith("IDR_MENU1"):
            start = index + 1
            break
    else:
        return [], 0

    roots: list[RcNode] = []
    stack: list[RcNode] = []
    for line in lines[start:]:
        stripped = line.strip()
        if stripped == "BEGIN":
            continue
        if stripped == "END":
            if stack:
                stack.pop()
            else:
                break
            continue
        popup = RC_POPUP.match(stripped)
        if popup:
            node = RcNode("popup", popup.group(1))
            if stack:
                stack[-1].children.append(node)
            else:
                roots.append(node)
            stack.append(node)
            continue
        item = RC_ITEM.match(stripped)
        if item:
            node = RcNode("command", item.group(1), item.group(2), "GRAYED" in item.group(3))
            if stack:
                stack[-1].children.append(node)
            continue
        if stripped == "MENUITEM SEPARATOR":
            # The separator is a layout element of the Win32 menu, not a
            # command: it is not carried over (R1).
            continue
    return roots, start


def remove_windows_specific(rc_roots: list[RcNode]) -> list[dict]:
    """Remove the Windows specific items from the base (R2).

    The items are the ones that carry a Windows only concept: the
    Direct2D / Direct3D / DirectInput / DWM renderers, the vsync and the
    status bar of the Win32 host (J5 puts the two border line ones on the
    removal side), and the Win32 window modes of the screen popup (J4).
    The Android menu has the Win32 tail items too, so they are removed
    from both sources.

    Returns the list of the removed items.
    """
    removed: list[dict] = []

    def walk(node: RcNode) -> None:
        keep: list[RcNode] = []
        for child in node.children:
            if child.kind == "command" and child.command in WINDOWS_COMMANDS:
                entry: dict = {"command": child.command, "label": child.label}
                note = windows_note(child.command)
                if note:
                    entry["note"] = note
                removed.append(entry)
                node.windows_removed += 1
                continue
            walk(child)
            keep.append(child)
        node.children = keep

    for root in rc_roots:
        walk(root)

    # The list is ordered by the class of the item: the tail block of
    # the host popup first, the window modes of the screen popup after.
    def sort_key(entry: dict) -> tuple[int, int]:
        order = 0 if entry["command"] in WINDOWS_HOST_COMMANDS else 1
        return (order, WINDOWS_COMMAND_ORDER.index(entry["command"]))

    removed.sort(key=sort_key)
    return removed


# --------------------------------------------------------------------------
# the Android menu (the hand written per machine variant)
# --------------------------------------------------------------------------


class AndroidNode:
    """A node of the Android menu of one machine."""

    __slots__ = ("kind", "label", "command", "children")

    def __init__(self, kind: str, label: str, command: str = ""):
        self.kind = kind
        self.label = label
        self.command = command
        self.children: list["AndroidNode"] = []

    def descendants(self) -> list["AndroidNode"]:
        out: list[AndroidNode] = []
        for child in self.children:
            out.append(child)
            out.extend(child.descendants())
        return out

    def command_ids(self) -> set[str]:
        return {node.command for node in self.descendants() if node.command}

    def labels(self) -> set[str]:
        return {node.label for node in self.descendants()}


ADD_NODE = re.compile(r"addNode\(")
FOR_HEADER = re.compile(r"for\s*\(\s*int\s+(\w+)\s*=\s*(\d+)\s*;\s*\1\s*<\s*(\d+)\s*;")
TO_STRING = re.compile(r'std::to_string\(\s*(\w+)\s*(?:\+\s*(\d+))?\s*\)')
ID_PLUS = re.compile(r"^([A-Za-z_][A-Za-z_0-9]*)\s*\+\s*(\w+)$")
ID_TAIL = re.compile(r"^(.*?)(\d+)$")


def split_arguments(text: str) -> list[str]:
    """Split the argument list of an `addNode` call on the top level commas."""
    args: list[str] = []
    depth = 0
    in_string = False
    escaped = False
    current: list[str] = []
    for char in text:
        if in_string:
            current.append(char)
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                in_string = False
            continue
        if char == '"':
            in_string = True
            current.append(char)
            continue
        if char in "([":
            depth += 1
        elif char in ")]":
            depth -= 1
        if char == "," and depth == 0:
            args.append("".join(current).strip())
            current = []
            continue
        current.append(char)
    tail = "".join(current).strip()
    if tail:
        args.append(tail)
    return args


def resolve_label(expression: str) -> tuple[str, int | None]:
    """The caption of an `addNode` call and the loop offset it uses."""
    literal = re.match(r'^"((?:[^"\\]|\\.)*)"', expression)
    if not literal:
        return expression, None
    text = literal.group(1)
    remainder = expression[literal.end():]
    to_string = TO_STRING.search(remainder)
    if to_string:
        return text, int(to_string.group(2) or 0)
    return text, None


def resolve_command(expression: str) -> tuple[str, bool]:
    """The command of an `addNode` call and whether it is built on a loop."""
    plus = ID_PLUS.match(expression)
    if plus:
        return plus.group(1), True
    return expression, False


def increment_id(base: str, offset: int) -> str:
    """`ID_SAVE_STATE0` with the offset 3 is `ID_SAVE_STATE3`."""
    if offset == 0:
        return base
    match = ID_TAIL.match(base)
    if not match:
        return base
    return f"{match.group(1)}{int(match.group(2)) + offset}"


def parse_android(path: pathlib.Path) -> tuple[list[AndroidNode], list[str]]:
    """Parse the menu the Android author wrote for one machine.

    The `for` loops of the source are expanded: the state slots and the
    DIP switch slots are written as a loop over an index.

    Returns the top level popups and the anomalies of the parse.
    """
    text = (REPO / path).read_text(encoding="utf-8", errors="replace")
    container = AndroidNode("popup", "__container__")
    variables: dict[str, AndroidNode] = {}
    anomalies: list[str] = []

    lines = text.split("\n")
    index = 0
    loop: tuple[str, int] | None = None
    while index < len(lines):
        stripped = lines[index].strip()
        index += 1
        if not stripped:
            continue
        header = FOR_HEADER.match(stripped)
        if header:
            loop = (header.group(1), int(header.group(3)))
            continue
        if stripped.startswith("}"):
            loop = None
            continue
        if not ADD_NODE.search(stripped):
            continue
        start = stripped.index("addNode(") + len("addNode(")
        args = split_arguments(stripped[start:].rstrip(");"))
        if len(args) < 4:
            anomalies.append(f"unreadable addNode call: {stripped}")
            continue
        label_text, label_offset = resolve_label(args[1])
        command_text, command_on_loop = resolve_command(args[3])
        kind = "popup" if args[2] == "Category" else "command"
        parent_name = args[0]

        if parent_name == "0":
            parent = container
        elif parent_name in variables:
            parent = variables[parent_name]
        else:
            anomalies.append(f"unknown parent variable: {parent_name}")
            parent = container

        if loop is not None and (label_offset is not None or command_on_loop):
            variable, count = loop
            for offset in range(count):
                label = f"{label_text}{offset + label_offset}" if label_offset is not None else label_text
                command = increment_id(command_text, offset) if command_on_loop else command_text
                node = AndroidNode(kind, label, command)
                parent.children.append(node)
                assignment = re.match(r"^(?:int\s+)?(\w+)\s*=\s*addNode\(", stripped)
                if assignment:
                    variables[assignment.group(1)] = node
            continue

        node = AndroidNode(kind, label_text, command_text)
        parent.children.append(node)
        assignment = re.match(r"^(?:int\s+)?(\w+)\s*=\s*addNode\(", stripped)
        if assignment:
            variables[assignment.group(1)] = node

    roots = container.children
    # The Android menu has a `Root` container; the registered data holds
    # its children.
    if len(roots) == 1 and roots[0].label == "Root":
        roots = roots[0].children
    return roots, anomalies


# --------------------------------------------------------------------------
# the match of the two sources
# --------------------------------------------------------------------------


def normalize_label(label: str) -> str:
    """The caption in lower case, with the spaces collapsed."""
    return re.sub(r"\s+", " ", label).strip().lower()


def label_tokens(label: str) -> list[str]:
    """The words of a caption."""
    return [token for token in re.split(r"[^0-9A-Za-z]+", label) if token]


def label_relation(left: str, right: str) -> bool:
    """True when the two captions are the same caption or a variant of it.

    The Android author shortens the captions of the `.rc` sometimes
    (`"MZ-1E05 (FD I/F)"` becomes `"MZ-1E05"`), and renames a popup
    sometimes (`"Drive"` becomes `"Floppy Drive"`).  A caption is a
    variant of the other one when the words of the shorter one are a
    contiguous part of the words of the longer one.
    """
    if left == right:
        return True
    left_tokens = label_tokens(left)
    right_tokens = label_tokens(right)
    if not left_tokens or not right_tokens:
        return False
    shorter, longer = (left_tokens, right_tokens)
    if len(shorter) > len(longer):
        shorter, longer = longer, shorter
    if len(shorter) == len(longer):
        return False
    for start in range(len(longer) - len(shorter) + 1):
        if longer[start:start + len(shorter)] == shorter:
            return True
    return False


def score_pair(rc_node: RcNode, android_node: AndroidNode) -> int:
    """The strength of the pairing of a `.rc` item with an Android item.

    Zero means "not the same item".  The evidence, from the strongest to
    the weakest: the same caption, the same command ID, a caption that is
    a variant of the other one, and the same commands below a popup.
    """
    if rc_node.kind != android_node.kind:
        return 0
    left = normalize_label(rc_node.label)
    right = normalize_label(android_node.label)
    if rc_node.kind == "command":
        if rc_node.command and rc_node.command == android_node.command:
            return SCORE_COMMAND
        if left == right:
            return SCORE_CAPTION
        if label_relation(left, right):
            return SCORE_VARIANT
        return 0
    if left == right:
        return SCORE_CAPTION
    if label_relation(left, right):
        return SCORE_VARIANT
    rc_commands = rc_node.command_ids()
    android_commands = android_node.command_ids()
    if rc_commands and android_commands:
        shared = len(rc_commands & android_commands)
        if shared:
            ratio = shared / min(len(rc_commands), len(android_commands))
            return int(SCORE_COMMAND_SET * ratio)
    rc_labels = rc_node.labels()
    android_labels = android_node.labels()
    if rc_labels and android_labels:
        shared = len(rc_labels & android_labels)
        if shared:
            ratio = shared / min(len(rc_labels), len(android_labels))
            return int(SCORE_LABEL_SET * ratio)
    return 0


def match_items(rc_children: list[RcNode], android_children: list[AndroidNode]):
    """Match the children of two menus (R3).

    The pairing of two items is scored by the evidence that they are the
    same item: the same caption, the same command ID, a caption that is
    a variant of the other one, or the same commands below a popup.  The
    pairs are the best scoring ones, one item of each menu at most.

    The pairing is not required to keep the order of the menus: the
    Android author moves an item around when he renames a popup, and the
    `.rc` stays the canonical order of the merged menu (R5).

    Returns the pairs `(rc index, android index)`, the `.rc` items that
    no Android item matches, and the Android items that no `.rc` item
    matches.
    """
    candidates: list[tuple[int, int, int]] = []
    for row, rc_child in enumerate(rc_children):
        for column, android_child in enumerate(android_children):
            score = score_pair(rc_child, android_child)
            if score >= MATCH_FLOOR:
                candidates.append((score, row, column))
    candidates.sort(key=lambda item: (-item[0], item[1], item[2]))
    used_rc: set[int] = set()
    used_android: set[int] = set()
    pairs: list[tuple[int, int]] = []
    for _, row, column in candidates:
        if row in used_rc or column in used_android:
            continue
        used_rc.add(row)
        used_android.add(column)
        pairs.append((row, column))
    rc_only = [index for index in range(len(rc_children)) if index not in used_rc]
    android_only = [index for index in range(len(android_children)) if index not in used_android]
    return pairs, rc_only, android_only


class MergedNode:
    """A node of the registered per machine menu."""

    __slots__ = ("kind", "label", "command", "origin", "note", "children")

    def __init__(self, kind: str, label: str, command: str = "", origin: str = "", note: str = ""):
        self.kind = kind
        self.label = label
        self.command = command
        self.origin = origin
        self.note = note
        self.children: list["MergedNode"] = []

    def to_json(self) -> dict:
        node: dict = {"kind": self.kind, "label": self.label, "origin": self.origin}
        if self.kind == "command" and self.command:
            node["command"] = self.command
        if self.note:
            node["note"] = self.note
        if self.kind == "popup":
            node["children"] = [child.to_json() for child in self.children]
        return node


def windows_note(command: str) -> str:
    if command in BORDERLINE_COMMANDS:
        return (
            "borderline: concept is portable, sits in the Win tail block; "
            "removed on the removal side, see README J5"
        )
    return ""


class Machine:
    """The extraction of one machine, with the judgments it needed."""

    def __init__(self, target: str):
        self.target = target
        self.judgments: list[tuple[str, str]] = []
        self.covered_judgments: list[tuple[str, str]] = []

    def judge(self, rule: str, item: str) -> None:
        if (rule, item) not in self.judgments:
            self.judgments.append((rule, item))

    def covered(self, rule: str, item: str) -> None:
        if (rule, item) not in self.covered_judgments:
            self.covered_judgments.append((rule, item))


def is_windows_specific(node: RcNode) -> bool:
    """True when the item is one of the Windows specific items (R2)."""
    return node.kind == "command" and node.command in WINDOWS_COMMANDS


def remove_windows_specific_android(android_roots: list[AndroidNode]) -> None:
    """Remove the Windows specific items from the Android menu (R2)."""
    def walk(node: AndroidNode) -> None:
        node.children = [
            child
            for child in node.children
            if not (child.kind == "command" and child.command in WINDOWS_COMMANDS)
        ]
        for child in node.children:
            walk(child)

    for root in android_roots:
        walk(root)


def merge_level(
    machine: Machine,
    rc_children: list[RcNode],
    android_children: list[AndroidNode],
) -> list[MergedNode]:
    """Merge one level of the two menus (R3, R4, R5).

    The order of the merged level follows the menu that holds all the
    items of the other one: when the Android menu has every item of the
    `.rc` (the NeoCSCP additions are the only difference), the order of
    the Android menu is the order of the merged level; when the Android
    menu dropped items of the `.rc` (J2, J3), the order of the `.rc` is
    the order of the merged level and the dropped items keep their place.
    """
    pairs, rc_only, android_only = match_items(rc_children, android_children)
    partner = {row: column for row, column in pairs}
    matched_android = {column for _, column in pairs}

    if not rc_only:
        # The Android menu holds every item of the `.rc`: the Android
        # order is the order of the merged level (the additions are in
        # it, and the `.rc` items keep their place in it).
        result: list[MergedNode] = []
        for column, android_child in enumerate(android_children):
            row = next((r for r, c in pairs if c == column), None)
            if row is None:
                result.append(merge_missing_android_item(android_child))
            else:
                result.append(
                    merge_item(machine, rc_children[row], android_child, rc_children)
                )
        return result

    # The Android menu dropped items of the `.rc`: the `.rc` order is the
    # order of the merged level (J2, R5).  The items the Android menu
    # adds are placed where the Android menu has them, relative to the
    # items both menus have.
    result = []
    for index, rc_child in enumerate(rc_children):
        if index in partner:
            result.append(
                merge_item(machine, rc_child, android_children[partner[index]], rc_children)
            )
        else:
            result.append(merge_missing_rc_item(rc_child))

    for column in android_only:
        node = merge_missing_android_item(android_children[column])
        following = None
        for later in range(column + 1, len(android_children)):
            if later in matched_android:
                following = later
                break
        position = None
        if following is not None:
            for index in range(len(rc_children)):
                if partner.get(index) == following:
                    position = index
                    break
        if position is None:
            result.append(node)
        else:
            result.insert(position, node)
    return result


def merge_item(
    machine: Machine,
    rc_node: RcNode,
    android_node: AndroidNode,
    rc_siblings: list[RcNode],
) -> MergedNode:
    """Merge an item both menus have (R4, R6).

    The `.rc` owns the caption and the command ID of the item (J1); the
    caption and the command ID of the Android menu are recorded in the
    note of the item.
    """
    if rc_node.kind == "popup":
        return merge_popup(machine, rc_node, android_node, rc_siblings)
    notes: list[str] = []
    if android_node.command and android_node.command != rc_node.command:
        if normalize_label(rc_node.label) != normalize_label(android_node.label):
            notes.append(f"Android: caption '{android_node.label}', {android_node.command}")
        else:
            notes.append(f"Android: {android_node.command}")
    if rc_node.grayed:
        notes.insert(0, ".rc marks GRAYED")
    merged = MergedNode(rc_node.kind, rc_node.label, rc_node.command, "rc")
    if notes:
        merged.note = ". ".join(notes)
    return merged


def merge_popup(
    machine: Machine,
    rc_node: RcNode,
    android_node: AndroidNode | None,
    rc_siblings: list[RcNode],
) -> MergedNode:
    """Merge one popup of the `.rc` with its Android counterpart (R6).

    The caption of the popup is the caption of the `.rc`; when that
    caption is not unique among its siblings, the caption of the Android
    menu is used, because the `.rc` caption cannot tell the two apart.
    """
    merged = MergedNode("popup", "", "", "rc")
    notes: list[str] = []

    if android_node is None:
        merged.label = rc_node.label
        machine.covered("popup-without-android", rc_node.label)
        notes.append("absent in Android menu")
        merged.children = merge_level(machine, rc_node.children, [])
        merged.note = "; ".join(notes)
        return merged

    counts: dict[str, int] = {}
    for sibling in rc_siblings:
        counts[sibling.label] = counts.get(sibling.label, 0) + 1
    ambiguous = counts.get(rc_node.label, 0) > 1
    if ambiguous and android_node.label != rc_node.label:
        merged.label = android_node.label
        item = f"{rc_node.label} -> {android_node.label}"
        if machine.target in REHEARSAL_MACHINES:
            machine.covered("ambiguous-rc-label", item)
        else:
            machine.judge("ambiguous-rc-label", item)
        notes.append(
            f".rc popup label is '{rc_node.label}'; Android normalizes to "
            f"'{android_node.label}'. Android label adopted."
        )
    else:
        merged.label = rc_node.label
        if rc_node.label != android_node.label:
            machine.covered("popup-renamed", f"{rc_node.label} / {android_node.label}")
            notes.append(
                f".rc popup label '{rc_node.label}' kept as canonical; "
                f"Android label '{android_node.label}'"
            )

    merged.children = merge_level(machine, rc_node.children, android_node.children)
    if rc_node.windows_removed:
        notes.append(
            f"{rc_node.windows_removed} Windows specific items removed "
            "(see removed_windows_specific)"
        )
    if notes:
        merged.note = "; ".join(notes)
    return merged


def merge_missing_rc_item(rc_node: RcNode) -> MergedNode:
    """An item of the `.rc` the Android menu does not have (J2, J3)."""
    notes: list[str] = []
    if rc_node.grayed:
        notes.append(".rc marks GRAYED")
    notes.append("absent in Android menu")
    merged = MergedNode(rc_node.kind, rc_node.label, rc_node.command, "rc")
    if rc_node.kind == "popup":
        merged.children = [merge_missing_rc_item(child) for child in rc_node.children]
    merged.note = "; ".join(notes)
    return merged


def merge_missing_android_item(android_node: AndroidNode) -> MergedNode:
    """An item the Android menu adds and the `.rc` does not have.

    The `origin` field of the item says it comes from the Android menu;
    the note says what class of addition it is.
    """
    note = "Android addition; absent in .rc"
    if android_node.kind == "popup":
        note += ". NeoCSCP-addition class."
    # The note of the children of an Android only popup is the note of
    # the popup: the `origin` says they come from the Android menu.
    merged = MergedNode(android_node.kind, android_node.label, android_node.command, "android", note)
    if android_node.kind == "popup":
        # The `origin` of the children says they come from the Android
        # menu; the note of the popup says the class of the addition.
        merged.children = [
            MergedNode(child.kind, child.label, child.command, "android")
            for child in android_node.children
        ]
    return merged


def merge_machine(
    machine: Machine, rc_roots: list[RcNode], android_roots: list[AndroidNode]
) -> list[MergedNode]:
    """Merge the two menus of one machine into the registered tree."""
    pairs, rc_only, android_only = match_items(rc_roots, android_roots)
    partner = {row: column for row, column in pairs}
    result: list[MergedNode] = []
    for index, rc_root in enumerate(rc_roots):
        if index in partner:
            result.append(merge_popup(machine, rc_root, android_roots[partner[index]], rc_roots))
        else:
            merged = MergedNode("popup", rc_root.label, "", "rc", "absent in Android menu")
            machine.covered("popup-without-android", rc_root.label)
            merged.children = [merge_missing_rc_item(child) for child in rc_root.children]
            result.append(merged)
    for column in android_only:
        merged = MergedNode(
            "popup",
            android_roots[column].label,
            "",
            "android",
            "Android addition; absent in .rc. NeoCSCP-addition class.",
        )
        merged.children = [
            merge_missing_android_item(child) for child in android_roots[column].children
        ]
        result.append(merged)
    return result


# --------------------------------------------------------------------------
# the Mac platform layer
# --------------------------------------------------------------------------


def platform_layer(draft: dict) -> MergedNode:
    """The `{platform}` popup of the Mac version, from the shared dataset."""
    section = draft["mac_product_menu"]
    nodes = {node["id"]: node for node in section["nodes"]}
    children_of: dict[str, list[str]] = {}
    for node in section["nodes"]:
        children_of.setdefault(node["parent_id"], []).append(node["id"])

    def build(node_id: str) -> MergedNode:
        node = nodes[node_id]
        merged = MergedNode(node["kind"], node.get("label", ""), "", "mac")
        for child_id in sorted(
            children_of.get(node_id, []), key=lambda i: nodes[i].get("ordinal", 0)
        ):
            merged.children.append(build(child_id))
        if node_id == "mac-menu-node:platform-root":
            merged.note = (
                "Mac platform layer, machine-independent; taken from draft-v7 "
                "mac_product_menu as-is."
            )
        return merged

    return build("mac-menu-node:platform-root")


# --------------------------------------------------------------------------
# the registered data of one machine
# --------------------------------------------------------------------------


def build(
    target: str, draft: dict
) -> tuple[dict, list[tuple[str, str]], list[tuple[str, str]], list[str]]:
    """Build the registered data of one machine."""
    machine = Machine(target)
    rc_path = rc_source(target)
    android_path = android_source(target)
    rc_roots, start_line = parse_rc(pathlib.Path(rc_path))
    android_roots: list[AndroidNode] = []
    anomalies: list[str] = []
    if android_path:
        android_roots, anomalies = parse_android(pathlib.Path(android_path))
    else:
        machine.judge("no-android-source", target)
    removed = remove_windows_specific(rc_roots)
    remove_windows_specific_android(android_roots)

    tree = merge_machine(machine, rc_roots, android_roots)
    tree.append(platform_layer(draft))

    sources: dict = {
        "rc": {
            "path": rc_path,
            "sha256": sha256(REPO / rc_path),
            "menu_block_start_line": start_line,
        },
        "mac_platform_layer": {
            "path": str(DRAFT),
            "section": "mac_product_menu",
        },
    }
    if android_path:
        sources["android_menu"] = {
            "path": android_path,
            "sha256": sha256(REPO / android_path),
        }

    data = {
        "machine": target,
        "schema": SCHEMA,
        "note": (
            "Mechanical extraction (TEM-0293): (Win .rc base - Windows-specific) "
            "+ Android-derived NeoCSCP additions + Mac platform additions. "
            "Generated by tools/neocscp/menu/extract_per_machine_menu.py; the "
            "SHA-256 of the originals is in sources."
        ),
        "removed_windows_specific": removed,
        "sources": sources,
        "tree": [node.to_json() for node in tree],
    }
    if machine.judgments:
        data["provisional"] = True
        data["provisional_items"] = [
            {"rule": rule, "item": item, "reason": PROVISIONAL_RULES[rule]}
            for rule, item in machine.judgments
        ]
    return data, machine.judgments, machine.covered_judgments, anomalies


def render(data: dict) -> str:
    """The text of a registered data file (the format of the rehearsal)."""
    return json.dumps(data, indent=1, sort_keys=True, ensure_ascii=False)


# --------------------------------------------------------------------------
# the diff against the registered data
# --------------------------------------------------------------------------


def flatten(node: dict, path: str) -> list[tuple[str, dict]]:
    out = [(path, node)]
    for index, child in enumerate(node.get("children", [])):
        out.extend(flatten(child, f"{path}/{index}:{child.get('label')}"))
    return out


def diff(generated: dict, registered: dict) -> list[tuple[str, str]]:
    """The differences of the extraction and the registered data.

    Every difference is returned with its class:

      * `structure` -- the shape of the menu differs (kind, caption,
        command ID, origin or the order of the children).  A difference
        of this class is a defect of the extractor.
      * `annotation` -- the `note` of a node differs.  The note is the
        prose of the rehearsal; the extractor writes its own prose.
      * `provenance` -- the top level block differs (the note of the
        file, the list of the removed Windows items, the sources).

    Returns the differences as `(class, text)` pairs.
    """
    lines: list[tuple[str, str]] = []
    for key in ("machine", "schema"):
        if generated.get(key) != registered.get(key):
            lines.append(
                (
                    "provenance",
                    f"top/{key}: registered={registered.get(key)!r} generated={generated.get(key)!r}",
                )
            )
    for key in ("removed_windows_specific", "sources"):
        if generated.get(key) != registered.get(key):
            lines.append((f"provenance:{key}", f"top/{key}: differs"))
    if generated.get("note") != registered.get("note"):
        lines.append(("provenance", "top/note: differs"))
    for key in ("provisional", "provisional_items"):
        if generated.get(key) != registered.get(key):
            lines.append((f"provenance:{key}", f"top/{key}: differs"))

    generated_nodes = dict(flatten({"children": generated["tree"]}, "tree"))
    registered_nodes = dict(flatten({"children": registered["tree"]}, "tree"))
    for path in sorted(set(generated_nodes) | set(registered_nodes)):
        left = registered_nodes.get(path)
        right = generated_nodes.get(path)
        if left is None:
            lines.append(("structure", f"{path}: only in the extraction: {right.get('label')!r}"))
            continue
        if right is None:
            lines.append(("structure", f"{path}: only in the registered data: {left.get('label')!r}"))
            continue
        for key in ("kind", "label", "command", "origin"):
            if left.get(key) != right.get(key):
                lines.append(
                    (
                        "structure",
                        f"{path}/{key}: registered={left.get(key)!r} generated={right.get(key)!r}",
                    )
                )
        if left.get("note") != right.get("note"):
            lines.append(
                (
                    "annotation",
                    f"{path}/note: registered={left.get('note')!r} generated={right.get('note')!r}",
                )
            )
    return lines


# --------------------------------------------------------------------------
# the command line
# --------------------------------------------------------------------------


def verify_sources(
    target: str,
    baseline_dir: pathlib.Path = DATA_DIR,
    root: pathlib.Path = None,
) -> list[str]:
    """The drift of the originals of one target against the registered data.

    The registered data of the target carries the SHA-256 of every original
    it was extracted from (`src/res/{target}.rc` and
    `src/Android/menu/{target}.cpp`).  This function compares the recorded
    digests with the digests of the files on disk and returns one line per
    difference.  An empty list means the originals are unchanged.

    The comparison is by CONTENT, never by the time of the file: a git
    checkout or a copy rolls the times back, so a time comparison would
    report a drift that is not there.

    The `root` is the tree the sources are read from; the default is the
    tree of the checkout.  A caller that judges a copy of the tree (the
    BuildBatch freshness stage, or a reproducer that works on a scratch
    copy) passes its own root.
    """
    base = pathlib.Path(root) if root is not None else REPO
    drift: list[str] = []
    registered_path = base / baseline_dir / f"{target}.json"
    if not registered_path.exists():
        return [f"no registered data: {baseline_dir}/{target}.json"]
    registered = json.loads(registered_path.read_text(encoding="utf-8"))
    for name, entry in registered.get("sources", {}).items():
        if name == "mac_platform_layer":
            continue
        path = entry.get("path")
        if not path or not (base / path).exists():
            drift.append(f"{name}: the original is gone")
            continue
        if sha256(base / path) != entry.get("sha256"):
            drift.append(f"{name}: {path} changed")
    return drift


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", action="append", default=[], help="a target to extract")
    parser.add_argument("--all", action="store_true", help="every target of the checkout")
    parser.add_argument("--diff", action="store_true", help="diff against the registered data")
    parser.add_argument(
        "--verify-sources",
        action="store_true",
        help="check the SHA-256 of the originals against the registered data",
    )
    parser.add_argument("--out-dir", help="write the data here instead of the data directory")
    parser.add_argument(
        "--baseline",
        help="the directory of the data to diff against (the default is the data directory)",
    )
    parser.add_argument(
        "--ledger",
        help="write the judgment ledger of the extraction here (JSON)",
    )
    arguments = parser.parse_args()

    draft = json.loads((REPO / DRAFT).read_text(encoding="utf-8"))
    selected = arguments.machine or (targets() if arguments.all else [])
    if not selected:
        parser.error("no target selected: use --machine or --all")

    out_dir = pathlib.Path(arguments.out_dir) if arguments.out_dir else DATA_DIR
    failures = 0
    ledger: list[dict] = []
    for target in selected:
        generated, judgments, covered, anomalies = build(target, draft)
        for rule, item in judgments:
            ledger.append(
                {
                    "machine": target,
                    "rule": rule,
                    "item": item,
                    "reason": PROVISIONAL_RULES[rule],
                    "kind": "new-judgment-point",
                }
            )
        for rule, item in covered:
            ledger.append(
                {
                    "machine": target,
                    "rule": rule,
                    "item": item,
                    "reason": COVERED_RULES[rule],
                    "kind": "covered-by-rehearsal",
                }
            )
        for anomaly in anomalies:
            ledger.append(
                {
                    "machine": target,
                    "rule": "android-parse-anomaly",
                    "item": anomaly,
                    "reason": "the Android menu could not be read completely",
                }
            )

        baseline_dir = pathlib.Path(arguments.baseline) if arguments.baseline else DATA_DIR
        registered_path = REPO / baseline_dir / f"{target}.json"
        registered = None
        if registered_path.exists():
            registered = json.loads(registered_path.read_text(encoding="utf-8"))

        if arguments.verify_sources:
            if registered is None:
                print(f"{target}: no registered data, nothing to verify")
                continue
            drift = verify_sources(target, pathlib.Path(baseline_dir))
            if drift:
                failures += 1
                for line in drift:
                    print(f"{target}: DRIFT {line}")
            else:
                print(f"{target}: sources unchanged")
            continue

        if arguments.diff:
            if registered is None:
                print(f"{target}: no registered data")
                continue
            lines = diff(generated, registered)
            if not lines:
                print(f"{target}: identical")
                continue
            failures += 1
            counts: dict[str, int] = {}
            for kind, _ in lines:
                counts[kind] = counts.get(kind, 0) + 1
            summary = ", ".join(f"{kind}={count}" for kind, count in sorted(counts.items()))
            print(f"{target}: {len(lines)} differences ({summary})")
            for kind, line in lines:
                print(f"  [{kind}] {line}")
            continue

        destination = REPO / out_dir / f"{target}.json"
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_text(render(generated), encoding="utf-8")
        print(f"{target}: wrote {out_dir}/{target}.json")

    if arguments.ledger:
        path = REPO / arguments.ledger
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(
            json.dumps(ledger, indent=1, sort_keys=True, ensure_ascii=False) + "\n",
            encoding="utf-8",
        )
        print(f"wrote {arguments.ledger}: {len(ledger)} entries")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
