#!/usr/bin/env python3
"""Generates the menu action table of the Mac version.

The table is the product form of the M4 menu facts of the persistent data:

  * `persistent/menu/draft-v7/menu-draft.json` holds the ledger of the
    commands with the facts of the two reference handlers: the
    configuration field every command writes, the calls it makes and the
    queries that mark the check items of the menus;
  * `persistent/resource-labels/labels.json` holds the numeric value of
    every resource identifier.  The menu of the Mac version is the menu of
    the Android build (the tree of the menu data is the tree of the Android
    menu constructors), so the identifiers of the Android branch of the
    resource header are the ones of the table;
  * `persistent/menu/draft-v7/wasm-gui-x1turbo-proposal.json` holds the
    menu tree of the machine, and the rules of the enablement of the items
    are the rules of `generate_macos_menu.py`.

The runtime of the Mac version reads no JSON: the table is the product form
of the facts, and the generator is the only way to write it.

The rules of the generator are the rules of the reference handlers:

  * a command that writes `config.F = LOWORD(wParam) - ID_BASE` (with an
    optional `* K` factor) is a member of a radio group.  The value of the
    member is the value of the configuration after the click, and the
    members of the group are the commands of the contiguous range of the
    numeric identifiers of the group;
  * a command that writes `config.F = (LOWORD(wParam) == ID_X)` is a member
    of a radio group of two items: the value of the member is the boolean
    of the comparison;
  * a command that writes `config.F = SCREEN_FILTER_X` is a member of the
    radio group of the filter items: the value of the member is the
    constant of the filter of the OSD of the Android build;
  * a command that writes `config.F = !config.F`, `1 - config.F`,
    `(config.F + 1) % N` or the sound enable of the OSD is a check item:
    the click flips or cycles the value of the field;
  * a command that writes no configuration field is a command action: the
    action is the call the reference handler makes, and the port performs
    it through the sink of the engine;
  * a command whose handler is guarded by a condition that holds only on
    the Windows host (`!defined(__ANDROID__)`, `SUPPORT_D3D9`,
    `SUPPORT_D2D1`) has no meaning on the Mac host: the item is inert.

The state of a check item is the state the reference handler queries:
`config.F` is true when the field is not zero, `config.F == 1` when the
field is one and `config.F > 0` when the field is positive.

Usage:
    python3 tools/neocscp/menu/generate_macos_menu_actions.py [--check]

`--check` writes nothing and fails when the product table differs from the
table the generator would write.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import pathlib
import re
import sys

REPO = pathlib.Path(__file__).resolve().parents[3]
DRAFT = pathlib.Path("persistent/menu/draft-v7/menu-draft.json")
PROPOSAL = pathlib.Path("persistent/menu/draft-v7/wasm-gui-x1turbo-proposal.json")
LABELS = pathlib.Path("persistent/resource-labels/labels.json")
ANDROID_OSD = pathlib.Path("src/Android/osd.h")
WINMAIN = pathlib.Path("src/win32/winmain.cpp")
TARGET = pathlib.Path("NeoCSCP/platform/mac/mac_menu_actions_data.cpp")

# The conditions of the reference handlers that hold only on the Windows
# host.  A command under one of them has no meaning on the Mac host.
WINDOWS_ONLY = re.compile(r"!defined\(__ANDROID__\)|SUPPORT_D3D9|SUPPORT_D2D1|WIN32")

# The shapes of the configuration assignment of the reference handlers.
OFFSET = re.compile(
    r"^config\.(?P<field>\w+) = \(?LOWORD\(wParam\) - (?P<base>ID_\w+)\)?( \* (?P<factor>\d+))?;$")
COMPARE = re.compile(r"^config\.(?P<field>\w+) = \(LOWORD\(wParam\) == (?P<base>ID_\w+)\);$")
FILTER = re.compile(r"^config\.(?P<field>\w+) = SCREEN_FILTER_(?P<filter>\w+);$")
TOGGLE = re.compile(r"^config\.(?P<field>\w+) = !config\.\w+;$")
FLIP = re.compile(r"^config\.(?P<field>\w+) = 1 - config\.\w+;$")
CYCLE = re.compile(r"^config\.(?P<field>\w+) = \(config\.\w+ \+ 1\) % (?P<modulus>\d+);$")
SOUND = re.compile(r"^config\.(?P<field>\w+) = emu->get_osd\(\)->soundEnable;$")
LITERAL = re.compile(r"^config\.(?P<field>\w+) = (?P<value>true|false);$")

# The calls of the reference handlers that are the action of a command.
CALL_ACTIONS = (
    ("emu->reset", "kReset"),
    ("emu->save_state", "kSaveState"),
    ("emu->load_state", "kLoadState"),
    ("emu->open_debugger", "kOpenDebugger"),
    ("emu->close_debugger", "kCloseDebugger"),
    ("emu->capture_screen", "kCaptureScreen"),
    ("emu->start_record_video", "kRecordMovie"),
    ("emu->start_record_sound", "kRecordSound"),
    ("emu->stop_record_video", "kRecordStop"),
    ("emu->stop_record_sound", "kRecordStop"),
    ("emu->stop_auto_key", "kAutoKeyStop"),
    ("emu->set_auto_key_char", "kSetAutoKeyChar"),
    ("start_auto_key", "kAutoKeyStart"),
    ("all_eject", "kExit"),
)

# The calls of the reference handlers that are the effect of a command.
CALL_EFFECTS = (
    ("emu->update_config", "kUpdateConfig"),
    ("clear_screen", "kClearScreen"),
    ("emu->set_host_window_size", "kRelayoutWindow"),
    ("set_window", "kRelayoutWindow"),
    ("emu->set_auto_key_char", "kSetAutoKeyChar"),
)

# The base identifiers of the arguments of the actions.
ARGUMENT_BASES = (
    ("kSaveState", "ID_SAVE_STATE0"),
    ("kLoadState", "ID_LOAD_STATE0"),
    ("kOpenDebugger", "ID_OPEN_DEBUGGER0"),
    ("kRecordMovie", "ID_HOST_REC_MOVIE_60FPS"),
)


def sha256(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def decode(expression: str) -> str:
    return base64.b64decode(expression).decode("utf-8", "replace")


class Labels:
    """The numeric value of the resource identifiers of the Android build.

    The resource header of the platform numbers a few identifiers
    differently in the two builds.  The menu of the Mac version is the menu
    of the Android build, so the identifiers of the Android branch are the
    ones of the table.
    """

    def __init__(self, dataset: dict) -> None:
        self._values: dict[str, int] = {}
        conditions = {condition["id"]: condition for condition in dataset["conditions"]}
        branches = {condition_id: self._branch(condition)
                    for condition_id, condition in conditions.items()}
        for label in dataset["labels"]:
            for definition in label["definitions"]:
                taken = all(branches.get(condition_id, False)
                            for condition_id in definition["condition_ids"])
                if taken:
                    self._values[label["symbol"]] = int(definition["integer_decimal"])
                    break

    @staticmethod
    def _branch(condition: dict) -> bool:
        name = condition["name"]
        expression = base64.b64decode(condition["value_bytes_base64"]).decode("utf-8", "replace")
        if name == "if":
            # The only taken branch of the resource header of the Android
            # build is the branch of `__ANDROID__`.
            return "__ANDROID__" in expression and "!" not in expression
        if name == "else":
            return False
        if name == "ifdef":
            return False
        if name == "ifndef":
            return True
        raise ValueError(f"the branch {name} {expression} of the resource header is not resolved")

    def value(self, symbol: str) -> int:
        value = self._values.get(symbol)
        if value is None:
            raise KeyError(f"the identifier {symbol} has no value in the Android branch")
        return value


def android_filters() -> dict[str, int]:
    """The filter constants of the OSD of the Android build."""
    text = (REPO / ANDROID_OSD).read_text(encoding="utf-8", errors="replace")
    constants: dict[str, int] = {}
    for name, value in re.findall(r"#define\s+SCREEN_FILTER_(\w+)\s+(\d+)", text):
        constants[name] = int(value)
    if not constants:
        raise ValueError("the filter constants of the Android OSD are not found")
    return constants


def load() -> tuple[dict, dict, Labels, dict[str, int]]:
    draft = json.loads((REPO / DRAFT).read_text(encoding="utf-8"))
    proposal = json.loads((REPO / PROPOSAL).read_text(encoding="utf-8"))
    labels = json.loads((REPO / LABELS).read_text(encoding="utf-8"))
    return draft, proposal, Labels(labels), android_filters()


def enabled_commands() -> list[str]:
    """The commands of the menu of the Mac version, in the order of the tree.

    The rules of the enablement of the items are the rules of the generator
    of the menu table of the Mac version, so the two tables of the product
    hold the same commands.
    """
    if str(REPO) not in sys.path:
        sys.path.insert(0, str(REPO))
    from tools.neocscp.menu.generate_macos_menu import build_rows, load as load_menu

    rows, _ = build_rows(*load_menu())
    commands: list[str] = []
    for row in rows:
        command = row["command"]
        # Lowercase commands are Mac product-local nodes.  Their state and
        # invocation live in MacShell and have no Android resource ID/action
        # entry to derive here.
        if (row["enabled"] and command.startswith("ID_") and
                command != "ID_SPECIAL_RESET" and command not in commands):
            commands.append(command)
    return commands


def android_groups(handler_unit: dict) -> dict[str, dict]:
    """The handler group of every command of the Android reference handler."""
    groups: dict[str, dict] = {}
    for group in handler_unit["invoke_groups"]:
        for label in group["labels"]:
            expression = label["expression"]
            if expression.startswith("ID_"):
                groups.setdefault(expression, group)
    return groups


def android_queries(handler_unit: dict) -> dict[str, str]:
    """The state expression of the check items of the Android reference."""
    states: dict[str, str] = {}
    for query in handler_unit["query_operations"]:
        if query["callee"] != "hMenu->CheckMenuItem":
            continue
        arguments = query["arguments"]
        if len(arguments) != 2:
            continue
        states.setdefault(arguments[0], arguments[1])
    return states


def condition_text(handler_unit: dict, condition_ids: list[str]) -> list[str]:
    conditions = {condition["id"]: condition for condition in handler_unit["conditions"]}
    texts = []
    for condition_id in condition_ids:
        condition = conditions.get(condition_id)
        if condition is None:
            continue
        texts.append(base64.b64decode(condition["expression_bytes_base64"]).decode("utf-8", "replace"))
    return texts


def classify(expression: str) -> dict:
    """The semantics of a configuration assignment of the reference handler."""
    match = OFFSET.match(expression)
    if match:
        return {
            "kind": "radio",
            "field": match.group("field"),
            "base": match.group("base"),
            "factor": int(match.group("factor") or 1),
        }
    match = COMPARE.match(expression)
    if match:
        return {
            "kind": "radio",
            "field": match.group("field"),
            "base": match.group("base"),
            "factor": 1,
            "compare": True,
        }
    match = FILTER.match(expression)
    if match:
        return {
            "kind": "radio",
            "field": match.group("field"),
            "base": "ID_FILTER_NONE",
            "factor": 1,
            "filter": match.group("filter"),
        }
    match = TOGGLE.match(expression)
    if match:
        return {"kind": "check", "field": match.group("field"), "rule": "kToggle"}
    match = FLIP.match(expression)
    if match:
        return {"kind": "check", "field": match.group("field"), "rule": "kFlip"}
    match = CYCLE.match(expression)
    if match:
        return {
            "kind": "check",
            "field": match.group("field"),
            "rule": "kCycle",
            "modulus": int(match.group("modulus")),
        }
    match = SOUND.match(expression)
    if match:
        return {"kind": "check", "field": match.group("field"), "rule": "kToggle"}
    match = LITERAL.match(expression)
    if match:
        return {"kind": "check", "field": match.group("field"), "rule": "kToggle"}
    raise ValueError(f"the assignment {expression} of the reference handler is not known")


def radio_value(entry: dict, command_id: int, labels: Labels, filters: dict[str, int]) -> int:
    """The value of the configuration after the click of a radio member."""
    if "filter" in entry:
        return filters[entry["filter"]]
    if entry.get("compare"):
        return 1 if command_id == labels.value(entry["base"]) else 0
    return (command_id - labels.value(entry["base"])) * entry["factor"]


def win_device_actions(labels: Labels) -> dict[str, dict]:
    """Derive state and effects from the Windows Device ID families, not x1turbo."""
    src = (REPO / WINMAIN).read_text(encoding="cp932", errors="replace")
    src = re.sub(r"//[^\n]*|/\*.*?\*/", "", src, flags=re.S)
    writes: dict[str, bool] = {}
    for match in re.finditer(r"((?:case ID_\w+:\s*)+)(.*?)(?:\bbreak\s*;)", src, re.S):
        cases, body = match.groups()
        for cmd in re.findall(r"case (ID_\w+):", cases):
            writes.setdefault(cmd, "emu->update_config()" in body)
    result: dict[str, dict] = {}

    def add(cmd: str, kind: str, field: str, *, base: str = "", value: int = 0) -> None:
        if cmd not in writes:
            raise ValueError(f"Windows Device command has no handler: {cmd}")
        result[cmd] = dict(
            command=cmd, id=labels.value(cmd), kind=kind, field=field,
            group=f"{field}:{base}" if base else "", value=value,
            rule="kToggle" if kind == "kCheck" else "kNone",
            predicate="kNonZero", modulus=0, action="kNone", argument=0,
            effects=["kUpdateConfig"] if writes[cmd] else [], comments=[])

    for base, field in re.findall(
        r"CheckMenuRadioItem\(hMenu,\s*(ID_(?:VM_\w+|CPU_POWER)0),[^,\n]+,\s*\1 \+ config\.(\w+),",
        src,
    ):
        for index in range(5 if field == "cpu_power" else 8):
            cmd = base[:-1] + str(index)
            add(cmd, "kRadio", field, base=base, value=index)
    assert {e["field"] for e in result.values()} == {
        "boot_mode","cpu_type","device_type","drive_type","keyboard_type","mouse_type",
        "joystick_type","sound_type","monitor_type","printer_type","serial_type","cpu_power"}
    for base, field in re.findall(
        r"CheckMenuItem\(hMenu,\s*(ID_VM_\w+0) \+ i,\s*\(config\.(\w+) & \(1 << i\)\)",
        src,
    ):
        for index in range(32):
            add(base[:-1]+str(index), "kCheck", f"{field}_bit_{index}")
    assert sum("_bit_" in e["field"] for e in result.values()) == 64
    for command, field in re.findall(
        r"CheckMenuItem\(hMenu,\s*(ID_VM_\w+),\s*config\.(\w+) \? MF_CHECKED : MF_UNCHECKED",
        src,
    ):
        add(command, "kCheck", field)
    assert {"ID_VM_SOUND_NOISE_FDD","ID_VM_SOUND_NOISE_CMT","ID_VM_SOUND_TAPE_SIGNAL",
            "ID_VM_SOUND_TAPE_VOICE","ID_VM_MONITOR_SCANLINE","ID_VM_MONITOR_SCANLINE_AUTO"} <= result.keys()
    return result


def build_entries() -> tuple[list[dict], list[dict]]:
    draft, _proposal, labels, filters = load()
    handler_unit = next(unit for unit in draft["handler_units"] if unit["platform"] == "android")
    groups = android_groups(handler_unit)
    states = android_queries(handler_unit)

    if str(REPO) not in sys.path:
        sys.path.insert(0, str(REPO))
    from tools.neocscp.menu.product_local import PRODUCT_LOCAL_ACTIONS

    entries: list[dict] = []
    radio_groups: dict[str, dict] = {}

    device = win_device_actions(labels)
    for command in dict.fromkeys([*enabled_commands(), *device]):
        if command in device:
            entry = device[command]
            entries.append(entry)
            if entry["group"]:
                record = radio_groups.setdefault(entry["group"],
                    {"name": entry["group"], "field": entry["field"], "members": []})
                record["members"].append(command)
            continue
        command_id = labels.value(command)
        group = groups.get(command)
        entry = {
            "command": command,
            "id": command_id,
            "kind": "kUnsupported",
            "group": "",
            "value": 0,
            "field": "",
            "predicate": "kNonZero",
            "rule": "kNone",
            "modulus": 0,
            "action": "kNone",
            "argument": 0,
            "effects": [],
            "comments": [],
        }
        if command in PRODUCT_LOCAL_ACTIONS:
            override = PRODUCT_LOCAL_ACTIONS[command]
            entry.update(override)
            entry["effects"] = list(override.get("effects", []))
            entry["comments"] = list(override.get("comments", []))
            entries.append(entry)
            continue
        if group is None:
            entries.append(entry)
            continue

        guards = condition_text(handler_unit, group["labels"][0].get("condition_ids", []))
        if any(WINDOWS_ONLY.search(guard) for guard in guards):
            # The handler of the command is a Windows only handler.
            entries.append(entry)
            continue

        assignments = [decode(item["expression_bytes_base64"]).strip()
                       for item in group["features"].get("config_assignments", [])]
        calls = [call["callee"] for call in group["features"].get("calls", [])]

        if assignments:
            semantics = classify(assignments[0])
            entry["field"] = semantics["field"]
            if semantics["kind"] == "radio":
                entry["kind"] = "kRadio"
                entry["value"] = radio_value(semantics, command_id, labels, filters)
                group_name = f"{semantics['field']}:{semantics['base']}"
                entry["group"] = group_name
                record = radio_groups.setdefault(
                    group_name,
                    {"name": group_name, "field": semantics["field"], "members": []})
                record["members"].append(command)
            else:
                entry["kind"] = "kCheck"
                entry["rule"] = semantics["rule"]
                entry["modulus"] = semantics.get("modulus", 0)
                state = states.get(command, "")
                if state.endswith("== 1"):
                    entry["predicate"] = "kEqualsOne"
                elif state.endswith("> 0"):
                    entry["predicate"] = "kGreaterZero"
                elif state.endswith("> 1"):
                    entry["predicate"] = "kGreaterOne"
        else:
            entry["kind"] = "kCommand"
            for callee, action in CALL_ACTIONS:
                if callee in calls:
                    entry["action"] = action
                    break
            else:
                if "callJavaFinish" in calls:
                    entry["action"] = "kExit"

        for callee, effect in CALL_EFFECTS:
            if callee in calls and effect not in entry["effects"]:
                entry["effects"].append(effect)

        for action, base in ARGUMENT_BASES:
            if entry["action"] == action:
                entry["argument"] = command_id - labels.value(base)
                break

        entries.append(entry)

    groups_list = [radio_groups[name] for name in sorted(radio_groups)]
    for index, record in enumerate(groups_list):
        record["index"] = index
        record["members"].sort(key=lambda member: labels.value(member))
        record["first_id"] = labels.value(record["members"][0])
        record["last_id"] = labels.value(record["members"][-1])
    return entries, groups_list


def render(entries: list[dict], groups: list[dict]) -> str:
    lines: list[str] = []
    lines.append("// The menu action table of the Mac version.")
    lines.append("//")
    lines.append("// This file is generated.  Do not edit it by hand: the writer of")
    lines.append("// the table is tools/neocscp/menu/generate_macos_menu_actions.py,")
    lines.append("// and the reproducer of the ticket runs the generator and compares")
    lines.append("// the result with this file.")
    lines.append("//")
    lines.append(f"// source: {DRAFT}")
    lines.append(f"// source sha256: {sha256(REPO / DRAFT)}")
    lines.append(f"// source: {WINMAIN}")
    lines.append(f"// source sha256: {sha256(REPO / WINMAIN)}")
    lines.append(f"// dataset: {LABELS}")
    lines.append(f"// dataset sha256: {sha256(REPO / LABELS)}")
    lines.append(f"// dataset: {PROPOSAL}")
    lines.append(f"// dataset sha256: {sha256(REPO / PROPOSAL)}")
    lines.append("")
    lines.append('#include "mac_menu_actions_data.hpp"')
    lines.append("#include <unordered_set>")
    lines.append("")
    lines.append("namespace neo::mac {")
    lines.append("namespace {")
    lines.append("")
    lines.append("// The radio groups of the menu: the members of a group are the commands")
    lines.append("// of the contiguous range of the numeric identifiers of the group, and")
    lines.append("// the value of the configuration selects the checked member.")
    lines.append("const neo::MenuActionGroup kMenuActionGroups[] = {")
    for record in groups:
        members = ", ".join(f'"{member}"' for member in record["members"])
        lines.append(
            f'    {{{record["index"]}, "{record["name"]}", "{record["field"]}", '
            f'{record["first_id"]}, {record["last_id"]}, {{{members}}}}},')
    lines.append("};")
    lines.append("")
    lines.append("// The commands of the menu of the Mac version.")
    lines.append("const neo::MenuActionSpec kMenuActionSpecs[] = {")
    for entry in entries:
        for comment in entry.get("comments", []):
            lines.append(f"    // {comment}")
        effects = ", ".join(f"MenuEffect::{effect}" for effect in entry["effects"])
        if not effects:
            effects = "MenuEffect::kNone"
        effects = "{" + effects + "}"
        lines.append(
            "    {"
            + ", ".join(
                [
                    f'"{entry["command"]}"',
                    str(entry["id"]),
                    f'MenuActionKind::{entry["kind"]}',
                    f'"{entry["group"]}"',
                    str(entry["value"]),
                    f'"{entry["field"]}"',
                    f'MenuCheckPredicate::{entry["predicate"]}',
                    f'MenuCheckRule::{entry["rule"]}',
                    str(entry["modulus"]),
                    f'MenuCommandAction::{entry["action"]}',
                    str(entry["argument"]),
                    effects,
                ]
            )
            + "},")
    lines.append("};")
    lines.append("")
    lines.append("} // namespace")
    lines.append("")
    lines.append("const std::vector<neo::MenuActionSpec>& mac_menu_action_specs() {")
    lines.append("  static const std::vector<MenuActionSpec> specs(")
    lines.append("      std::begin(kMenuActionSpecs), std::end(kMenuActionSpecs));")
    lines.append("  return specs;")
    lines.append("}")
    lines.append("")
    lines.append("const std::vector<neo::MenuActionGroup>& mac_menu_action_groups() {")
    lines.append("  static const std::vector<MenuActionGroup> groups(")
    lines.append("      std::begin(kMenuActionGroups), std::end(kMenuActionGroups));")
    lines.append("  return groups;")
    lines.append("}")
    lines.append("")
    lines.append("bool mac_is_device_menu_action(const std::string& command) {")
    lines.append("  static const std::unordered_set<std::string> commands{")
    _, _, labels, _ = load()
    for cmd in sorted(win_device_actions(labels)):
        lines.append(f'    "{cmd}",')
    lines.append("  };")
    lines.append("  return commands.count(command) != 0;")
    lines.append("}")
    lines.append("")
    lines.append("} // namespace neo::mac")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check the product table instead of writing it")
    arguments = parser.parse_args()

    entries, groups = build_entries()
    text = render(entries, groups)
    target = REPO / TARGET

    if arguments.check:
        if not target.exists():
            print(f"check FAIL : {TARGET} does not exist")
            return 1
        if target.read_text(encoding="utf-8") != text:
            print(f"check FAIL : {TARGET} differs from the generated table")
            return 1
        print(f"check ok   : {TARGET} is the generated table of the menu actions")
        return 0

    target.write_text(text, encoding="utf-8")
    print(f"wrote {TARGET}: {len(entries)} commands, {len(groups)} radio groups")
    return 0


if __name__ == "__main__":
    sys.exit(main())
