#!/usr/bin/env python3
"""Generates the per-machine menu tables of the Mac version.

The shared dataset of the Mac version (`persistent/menu/draft-v7/`) builds
one menu for every machine.  The rehearsal of 2026-12-05 registered the
menus of the machines that have their own menu in
`persistent/menu-data/{machine}.json`: the nodes of the tree carry the
label, the origin (`rc` / `android` / `mac`) and the canonical command ID
of the Windows reference (`src/res/{machine}.rc`).

This generator turns those registered datasets into the product form of
the Mac version: one translation unit,
`NeoCSCP/platform/mac/mac_menu_data_per_machine.cpp`, that holds one table
per machine and the dispatcher that picks the table of the running
machine.  The runtime of the Mac version reads no JSON: the table is the
product form of the registered data, and this generator is the only way
to write it.  A later correction of the classification in the registered
JSON therefore flows in by regeneration, not by hand.

The rules of the generator:

  * the registered tree is the display order: the order of the children
    of a node is the order of the JSON array, and the ordinal of a node
    is its index among its siblings;
  * a node whose origin is `mac` is not written: the registered data
    carries a copy of the Mac platform layer, and the platform layer of
    the product is generated from the canonical source of the product
    (`mac_product_menu` of the shared dataset), exactly as the shared
    table does.  The platform layer is therefore shown once, and it is
    the same one as the shared table shows;
  * a command is available when the persistent ledger knows it: the
    ledger of the commands is the authority of "this command exists in
    the product".  A command the ledger does not know is drawn disabled,
    so that it is never offered as an action;
  * the ID of a command is the canonical ID of `src/res/{machine}.rc`
    (the Android side remap of the registered data is NOT used: the
    dispatch authority is the canonical ID).

Usage:
    python3 tools/neocscp/menu/generate_macos_menu_per_machine.py [--check]

`--check` writes nothing and fails when the product table differs from
the table the generator would write.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import sys

REPO = pathlib.Path(__file__).resolve().parents[3]
DATA_DIR = pathlib.Path("persistent/menu-data")
DRAFT = pathlib.Path("persistent/menu/draft-v7/menu-draft.json")
PROPOSAL = pathlib.Path("persistent/menu/draft-v7/wasm-gui-x1turbo-proposal.json")
TARGET = pathlib.Path("NeoCSCP/platform/mac/mac_menu_data_per_machine.cpp")

# The label the platform layer of the product carries in the data; the
# runtime resolves it to the name of the platform (mac_platform_menu_name).
PLATFORM_LABEL = "{platform}"


def sha256(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def cpp_string(value: str) -> str:
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def cpp_ident(machine: str) -> str:
    return "".join(ch if ch.isalnum() else "_" for ch in machine)


def load_draft() -> dict:
    return json.loads((REPO / DRAFT).read_text(encoding="utf-8"))


def known_commands(draft: dict) -> set[str]:
    """The commands the persistent ledger knows."""
    return {entry["command_key"] for entry in draft["commands"]}


def platform_rows(draft: dict, proposal: dict) -> tuple[list[dict], list[int]]:
    """The rows of the Mac platform layer, from the canonical source.

    The source is the `mac_product_menu` section of the shared dataset:
    the same section that builds the platform layer of the shared table.
    The rows therefore are the platform layer of the shared table, and
    the product shows one platform layer only.

    Two nodes of the platform layer hang in a top level of the shared
    tree (`Open Home Folder` in Control, `Sleep Inhibit On / Off` in
    Host).  Their parent is a node of the proposal of the shared tree,
    so the row carries the name of the top level it belongs to; the
    machine tree provides the top level of the same name.
    """
    product = draft.get("mac_product_menu", {})
    nodes = product.get("nodes", [])
    labels = {node["id"]: node.get("label", "") for node in proposal["nodes"]}
    index_of: dict[str, int] = {}
    rows: list[dict] = []
    roots: list[int] = []
    for node in nodes:
        parent_id = node.get("parent_id", "external-root")
        parent = -1
        parent_label = ""
        if parent_id != "external-root":
            if parent_id in index_of:
                parent = index_of[parent_id]
            elif parent_id in labels:
                # The parent is a top level of the shared tree: the machine
                # tree provides the top level of the same name.
                parent_label = labels[parent_id]
            else:
                raise ValueError(f"the platform node has an unknown parent: {parent_id}")
        index = len(rows)
        index_of[node["id"]] = index
        rows.append(
            {
                "id": node["id"],
                "label": node.get("label", ""),
                "kind": node["kind"],
                "command": node.get("canonical_command_key", ""),
                "parent": parent,
                "parent_label": parent_label,
                "ordinal": int(node.get("ordinal", 0)),
                "enabled": bool(node.get("enabled", True)),
            }
        )
        if parent == -1 and not parent_label:
            roots.append(index)
    return rows, roots


def machine_rows(machine: str, data: dict, known: set[str]) -> tuple[list[dict], list[int]]:
    """The rows of the registered tree of one machine."""
    rows: list[dict] = []
    roots: list[int] = []

    def emit(node: dict, parent: int, path: str, ordinal: int) -> None:
        if node.get("origin") == "mac":
            # The registered data carries a copy of the Mac platform layer.
            # The platform layer of the product is generated from the
            # canonical source, so the copy is not written: the product
            # shows the platform layer once.
            return
        kind = node.get("kind", "command")
        command = node.get("command", "")
        label = node.get("label", "")
        enabled = True
        if kind == "command":
            if not command:
                enabled = False
            elif command not in known:
                # The ledger of the commands does not know the command:
                # it is drawn disabled, so that it is never offered.
                enabled = False
            if not label:
                label = command
        index = len(rows)
        rows.append(
            {
                "id": f"{machine}-menu-node:{path}",
                "label": label,
                "kind": kind,
                "command": command,
                "parent": parent,
                "ordinal": ordinal,
                "enabled": enabled,
            }
        )
        if parent == -1:
            roots.append(index)
        for child_ordinal, child in enumerate(node.get("children", [])):
            emit(child, index, f"{path}.{child_ordinal}", child_ordinal)

    for root_ordinal, root in enumerate(data.get("tree", [])):
        emit(root, -1, str(root_ordinal), root_ordinal)
    return rows, roots


def render(machines: list[dict], draft_hash: str) -> str:
    lines: list[str] = []
    lines.append("// The per-machine menu tables of the Mac version.")
    lines.append("//")
    lines.append("// This file is generated.  Do not edit it by hand: the writer of")
    lines.append("// the tables is tools/neocscp/menu/generate_macos_menu_per_machine.py,")
    lines.append("// and the reproducer of the ticket runs the generator and compares")
    lines.append("// the result with this file.")
    lines.append("//")
    for machine in machines:
        lines.append(f"// source: {machine['path']}")
        lines.append(f"// source sha256: {machine['sha256']}")
    lines.append(f"// dataset: {DRAFT}")
    lines.append(f"// dataset sha256: {draft_hash}")
    lines.append("")
    lines.append('#include "mac_menu_data_per_machine.hpp"')
    lines.append("")
    lines.append('#include "mac_menu_data.hpp"')
    lines.append("")
    lines.append("#include <cstddef>")
    lines.append("#include <string>")
    lines.append("#include <vector>")
    lines.append("")
    lines.append("namespace neo::mac {")
    lines.append("namespace {")
    lines.append("")
    for machine in machines:
        ident = cpp_ident(machine["machine"])
        lines.append(f"// The menu of the machine {machine['machine']}: the registered data")
        lines.append(f"// {machine['path']} (the canonical command IDs of")
        lines.append("// src/res/" + machine["machine"] + ".rc).")
        lines.append(f"const MacMenuNodeData k{ident}MenuNodes[] = {{")
        for row in machine["rows"]:
            kind = {"popup": "Popup", "command": "Command", "separator": "Separator"}[row["kind"]]
            enabled = "true" if row["enabled"] else "false"
            lines.append(
                "    {"
                + ", ".join(
                    [
                        cpp_string(row["id"]),
                        cpp_string(row["label"]),
                        f"MacMenuNodeKind::{kind}",
                        cpp_string(row["command"]),
                        str(row["parent"]),
                        str(row["ordinal"]),
                        enabled,
                    ]
                )
                + "},"
            )
        lines.append("};")
        lines.append("")
        lines.append(f"const int k{ident}MenuRootIndices[] = {{")
        lines.append("    " + ", ".join(str(index) for index in machine["roots"]))
        lines.append("};")
        lines.append("")

    lines.append("// The rows of one table, with the name of the platform resolved.")
    lines.append("std::vector<MacMenuNodeData> make_rows(const MacMenuNodeData* nodes,")
    lines.append("                                      std::size_t count) {")
    lines.append("  std::vector<MacMenuNodeData> rows;")
    lines.append("  rows.reserve(count);")
    lines.append("  for (std::size_t index = 0; index < count; ++index) {")
    lines.append("    MacMenuNodeData row = nodes[index];")
    lines.append(f'    if (row.label == "{PLATFORM_LABEL}") row.label = mac_platform_menu_name();')
    lines.append("    rows.push_back(std::move(row));")
    lines.append("  }")
    lines.append("  return rows;")
    lines.append("}")
    lines.append("")
    for machine in machines:
        ident = cpp_ident(machine["machine"])
        lines.append(f"const std::vector<MacMenuNodeData>& {ident}_menu_nodes() {{")
        lines.append(f"  static const std::vector<MacMenuNodeData> nodes =")
        lines.append(f"      make_rows(k{ident}MenuNodes, std::size(k{ident}MenuNodes));")
        lines.append("  return nodes;")
        lines.append("}")
        lines.append("")
        lines.append(f"const std::vector<int>& {ident}_menu_root_indices() {{")
        lines.append(f"  static const std::vector<int> roots(std::begin(k{ident}MenuRootIndices),")
        lines.append(f"                                             std::end(k{ident}MenuRootIndices));")
        lines.append("  return roots;")
        lines.append("}")
        lines.append("")
    lines.append("} // namespace")
    lines.append("")
    lines.append("bool mac_menu_has_per_machine_dataset(const std::string& machine) {")
    for machine in machines:
        lines.append(f'  if (machine == "{machine["machine"]}") return true;')
    lines.append("  return false;")
    lines.append("}")
    lines.append("")
    lines.append("const std::vector<MacMenuNodeData>& mac_menu_nodes_per_machine(")
    lines.append("    const std::string& machine) {")
    for machine in machines:
        ident = cpp_ident(machine["machine"])
        lines.append(f'  if (machine == "{machine["machine"]}") return {ident}_menu_nodes();')
    lines.append("  // Every other machine keeps the shared dataset.")
    lines.append("  return mac_menu_nodes();")
    lines.append("}")
    lines.append("")
    lines.append("const std::vector<int>& mac_menu_root_indices_per_machine(")
    lines.append("    const std::string& machine) {")
    for machine in machines:
        ident = cpp_ident(machine["machine"])
        lines.append(
            f'  if (machine == "{machine["machine"]}") return {ident}_menu_root_indices();')
    lines.append("  // Every other machine keeps the shared dataset.")
    lines.append("  return mac_menu_root_indices();")
    lines.append("}")
    lines.append("")
    lines.append("} // namespace neo::mac")
    lines.append("")
    return "\n".join(lines)


def build() -> tuple[str, list[dict]]:
    draft = load_draft()
    known = known_commands(draft)
    proposal = json.loads((REPO / PROPOSAL).read_text(encoding="utf-8"))
    platform, platform_roots = platform_rows(draft, proposal)
    machines: list[dict] = []
    for path in sorted(DATA_DIR.glob("*.json")):
        data = json.loads((REPO / path).read_text(encoding="utf-8"))
        machine = data.get("machine") or path.stem
        if machine != path.stem:
            raise ValueError(f"the machine of {path} is not the name of the file: {machine}")
        rows, roots = machine_rows(machine, data, known)
        # The platform layer is appended after the rows of the machine, as
        # the shared table does: the node indices of the machine stay
        # stable and the platform layer is the last top level of the menu.
        offset = len(rows)
        for row in platform:
            item = dict(row)
            if item["parent"] >= 0:
                item["parent"] += offset
            elif item["parent_label"]:
                # The parent is a top level of the machine tree: the row
                # hangs in the top level of the same name.
                target = None
                for index, machine_row in enumerate(rows):
                    if machine_row["parent"] != -1:
                        continue
                    if machine_row["label"] != item["parent_label"]:
                        continue
                    target = index
                    break
                if target is None:
                    raise ValueError(
                        f"the machine {machine} has no top level named "
                        f"{item['parent_label']} for the platform node {item['id']}")
                item["parent"] = target
            else:
                item["parent"] = -1
            rows.append(item)
        for index in platform_roots:
            roots.append(index + offset)
        machines.append(
            {
                "machine": machine,
                "path": str(path),
                "sha256": sha256(REPO / path),
                "rows": rows,
                "roots": roots,
            }
        )
    text = render(machines, sha256(REPO / DRAFT))
    return text, machines


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check the product table instead of writing it")
    arguments = parser.parse_args()

    text, machines = build()
    target = REPO / TARGET

    if arguments.check:
        if not target.exists():
            print(f"check FAIL : {TARGET} does not exist")
            return 1
        current = target.read_text(encoding="utf-8")
        if current != text:
            print(f"check FAIL : {TARGET} differs from the generated table")
            return 1
        print(f"check ok   : {TARGET} is the generated table of the registered menu data")
        return 0

    target.write_text(text, encoding="utf-8")
    for machine in machines:
        disabled = sum(1 for row in machine["rows"] if not row["enabled"])
        print(
            f"wrote {TARGET}: machine {machine['machine']}: {len(machine['rows'])} nodes, "
            f"{len(machine['roots'])} roots, {disabled} disabled commands"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
