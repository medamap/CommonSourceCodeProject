#!/usr/bin/env python3
"""Generates the menu table of the Mac version from the persistent menu data.

The persistent menu data is the dataset of the M4 menu pipeline (TEM-0027):
`persistent/menu/draft-v7/wasm-gui-x1turbo-proposal.json` holds the menu
nodes of the machine, and `persistent/menu/draft-v7/menu-draft.json` holds the
ledger of the commands (their category, their classification rule and the
hardware capability guards of their handlers).

The generator writes one translation unit of the product:
`NeoCSCP/platform/mac/mac_menu_data.cpp`.  The runtime of the Mac version
therefore reads no JSON: the table is the product form of the persistent
data, and the generator is the only way to write it.

The rules of the generator are the rules of the dataset, not inventions:

  * the display roots are the `top_level_node_ids` of the proposal: the
    presentation contract of the proposal says that the raw "Root" container
    is evidence only and that the display begins at its ordered children;
  * the order of the siblings is the `ordinal` of the proposal, ascending;
  * a command is enabled when its handler has no hardware capability guard
    (the guards are the capability symbols of the machine: USE_FLOPPY_DISK,
    USE_TAPE, ...).  The Mac host provides no machine capability, so the
    guarded commands are not available and are drawn as disabled;
  * a command that the proposal lists as a proposed exclusion is drawn as
    disabled as well: the exclusion is not approved by the boss, so the item
    stays visible, but it is not offered as an available action;
  * the label of a node is the label of the proposal; a node whose label is
    unresolved is drawn with its command key, so that no empty row is drawn.

Usage:
    python3 tools/neocscp/menu/generate_macos_menu.py [--check]

`--check` writes nothing and fails when the product table differs from the
table the generator would write.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import sys

if __package__ in (None, ""):
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[3]))
    __package__ = "tools.neocscp.menu"

from .product_local import PRODUCT_LOCAL_NODES, mac_platform_nodes

REPO = pathlib.Path(__file__).resolve().parents[3]
PROPOSAL = pathlib.Path("persistent/menu/draft-v7/wasm-gui-x1turbo-proposal.json")
DRAFT = pathlib.Path("persistent/menu/draft-v7/menu-draft.json")
TARGET = pathlib.Path("NeoCSCP/platform/mac/mac_menu_data.cpp")


def sha256(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def cpp_string(value: str) -> str:
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def load() -> tuple[dict, dict]:
    proposal = json.loads((REPO / PROPOSAL).read_text(encoding="utf-8"))
    draft = json.loads((REPO / DRAFT).read_text(encoding="utf-8"))
    return proposal, draft


def build_rows(proposal: dict, draft: dict) -> tuple[list[dict], list[int]]:
    commands = {entry["command_key"]: entry for entry in draft["commands"]}
    excluded = {entry["node_id"] for entry in proposal.get("proposed_exclusions", [])}
    nodes = proposal["nodes"]
    by_id = {node["id"]: node for node in nodes}

    # The display roots are the top level nodes of the proposal.  The raw
    # "Root" container is evidence only (presentation_contract).
    roots = list(proposal["top_level_node_ids"])

    children: dict[str, list[dict]] = {}
    for node in nodes:
        parent = node["parent_id"]
        if parent == "external-root":
            continue
        if parent in by_id and by_id[parent]["kind"] == "popup":
            children.setdefault(parent, []).append(node)
    for parent in children:
        children[parent].sort(key=lambda item: (item.get("ordinal", 0), item["id"]))

    rows: list[dict] = []
    index_of: dict[str, int] = {}

    def emit(node: dict, parent: int) -> int:
        index = len(rows)
        index_of[node["id"]] = index
        kind = node["kind"]
        command_key = node.get("canonical_command_key") or ""
        label = node.get("label") or ""
        enabled = True
        if kind == "command":
            entry = commands.get(command_key)
            if entry is None:
                enabled = False
            else:
                guards = entry.get("hardware_guard_symbols") or []
                if guards:
                    enabled = False
            if node["id"] in excluded:
                enabled = False
            if not label:
                label = command_key
        rows.append(
            {
                "id": node["id"],
                "label": label,
                "kind": kind,
                "command": command_key,
                "parent": parent,
                "ordinal": int(node.get("ordinal", 0)),
                "enabled": enabled,
            }
        )
        for child in children.get(node["id"], []):
            emit(child, index)
        return index

    root_indices: list[int] = []
    for root_id in roots:
        node = by_id[root_id]
        root_indices.append(emit(node, -1))

    # Mac product-local nodes are declared in the persistent menu definition,
    # not hand-appended to the generated C++ product.  They deliberately stay
    # after the Android-derived rows so existing node indices remain stable.
    product = draft.get("mac_product_menu", {})
    for override in product.get("node_overrides", []):
        command = override.get("command", "")
        for row in rows:
            if row["command"] == command:
                if "enabled" in override:
                    row["enabled"] = bool(override["enabled"])
                break
        else:
            raise ValueError(f"Mac product override refers to unknown command: {command}")

    for node in mac_platform_nodes(product):
        parent_id = node.get("parent_id", "external-root")
        parent = -1
        if parent_id != "external-root":
            if parent_id not in index_of:
                raise ValueError(f"Mac product node has unknown parent: {parent_id}")
            parent = index_of[parent_id]
        index = len(rows)
        index_of[node["id"]] = index
        rows.append(
            {
                "id": node["id"],
                "label": node.get("label", ""),
                "kind": node["kind"],
                "command": node.get("canonical_command_key", ""),
                "parent": parent,
                "ordinal": int(node.get("ordinal", 0)),
                "enabled": bool(node.get("enabled", True)),
                "comment": None,
            }
        )
        if parent == -1:
            root_indices.append(index)

    # The product-local items of the Mac version (TEM-0194, TEM-0195).  They
    # are not in the shared dataset (the dataset was frozen before them),
    # and the product form of the menu carries them.
    for node in PRODUCT_LOCAL_NODES:
        parent_id = node["parent_id"]
        if parent_id not in index_of:
            raise ValueError(f"the product-local node has an unknown parent: {parent_id}")
        index = len(rows)
        index_of[node["id"]] = index
        rows.append(
            {
                "id": node["id"],
                "label": node["label"],
                "kind": node["kind"],
                "command": node["command"],
                "parent": index_of[parent_id],
                "ordinal": int(node["ordinal"]),
                "enabled": True,
                "comment": node["comment"],
            }
        )
    return rows, root_indices


def render(rows: list[dict], root_indices: list[int], proposal_hash: str, draft_hash: str) -> str:
    lines: list[str] = []
    lines.append("// The menu table of the Mac version.")
    lines.append("//")
    lines.append("// This file is generated.  Do not edit it by hand: the writer of")
    lines.append("// the table is tools/neocscp/menu/generate_macos_menu.py, and the")
    lines.append("// reproducer of the ticket runs the generator and compares the")
    lines.append("// result with this file.")
    lines.append("//")
    lines.append(f"// source: {PROPOSAL}")
    lines.append(f"// source sha256: {proposal_hash}")
    lines.append(f"// dataset: {DRAFT}")
    lines.append(f"// dataset sha256: {draft_hash}")
    lines.append("")
    lines.append('#include "mac_menu_data.hpp"')
    lines.append("")
    lines.append("#include <vector>")
    lines.append("")
    lines.append("namespace neo::mac {")
    lines.append("namespace {")
    lines.append("")
    lines.append("// The nodes of the menu, in the display order of the proposal: the")
    lines.append("// roots first, then the children of every node in the ordinal order.")
    lines.append("const MacMenuNodeData kMenuNodes[] = {")
    for row in rows:
        kind = {"popup": "Popup", "command": "Command", "separator": "Separator"}[row["kind"]]
        enabled = "true" if row["enabled"] else "false"
        if row.get("comment"):
            lines.append("    // " + row["comment"])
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
    lines.append("const int kMenuRootIndices[] = {")
    lines.append("    " + ", ".join(str(index) for index in root_indices))
    lines.append("};")
    lines.append("")
    lines.append("} // namespace")
    lines.append("")
    lines.append("const char* mac_platform_menu_name() {")
    lines.append("#if defined(NEO_OLDMAC_BUILD)")
    lines.append('  return "OldMac";')
    lines.append("#else")
    lines.append('  return "Mac";')
    lines.append("#endif")
    lines.append("}")
    lines.append("")
    lines.append("const std::vector<MacMenuNodeData>& mac_menu_nodes() {")
    lines.append("  static const std::vector<MacMenuNodeData> nodes = [] {")
    lines.append("    std::vector<MacMenuNodeData> all(std::begin(kMenuNodes), std::end(kMenuNodes));")
    lines.append("    for (auto& node : all) {")
    lines.append('      if (node.label == "{platform}") node.label = mac_platform_menu_name();')
    lines.append("    }")
    lines.append("    return all;")
    lines.append("  }();")
    lines.append("  return nodes;")
    lines.append("}")
    lines.append("")
    lines.append("const std::vector<int>& mac_menu_root_indices() {")
    lines.append("  static const std::vector<int> roots(")
    lines.append("      std::begin(kMenuRootIndices), std::end(kMenuRootIndices));")
    lines.append("  return roots;")
    lines.append("}")
    lines.append("")
    lines.append("} // namespace neo::mac")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check the product table instead of writing it")
    arguments = parser.parse_args()

    proposal, draft = load()
    rows, root_indices = build_rows(proposal, draft)
    text = render(rows, root_indices, sha256(REPO / PROPOSAL), sha256(REPO / DRAFT))
    target = REPO / TARGET

    if arguments.check:
        if not target.exists():
            print(f"check FAIL : {TARGET} does not exist")
            return 1
        current = target.read_text(encoding="utf-8")
        if current != text:
            print(f"check FAIL : {TARGET} differs from the generated table")
            return 1
        print(f"check ok   : {TARGET} is the generated table of the persistent menu data")
        return 0

    target.write_text(text, encoding="utf-8")
    disabled = sum(1 for row in rows if not row["enabled"])
    print(
        f"wrote {TARGET}: {len(rows)} nodes, {len(root_indices)} roots, "
        f"{disabled} disabled commands"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
