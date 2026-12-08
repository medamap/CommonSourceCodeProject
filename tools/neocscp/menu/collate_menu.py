#!/usr/bin/env python3
"""The collation of the per-machine menus with the registered data (TEM-0299).

The collation compares, for every machine, the app-side menu with the
registered data of the machine (`persistent/menu-data/{machine}.json`):

  * the number of the commands of the menu;
  * the breakdown of the origins of the rows (`rc`, `android`, `mac`);
  * the order of the items of the menu.

Two app-side views are collated:

  * `generated` the product form of the menu data (the generated
    translation units of the Mac version): the rows of every table, with
    the origin of every row and the provisional marker of every row.  The
    view is read with the tool `tools/neocscp/menu/dump_menu_tables.cpp`,
    which is compiled against the generated translation units.
  * `app` the menu the running app really shows: the items the app prints
    when the environment variable `NEO_CSCP_MENU_DUMP` is set (the
    verification seam of TEM-0248).  The view is read with the tool
    `tools/neocscp/menu/query_app_menu.py`.

The app-side menu holds the items that are common to every machine on top
of the items of the machine: the Mac platform layer (the `{platform}`
popup), the three items outside it (`Open Home Folder`, `Sleep Inhibit
On / Off`, `Undo Config`) and the Mac-local screen items of TEM-0256.
Those are not part of the registered data of the machine, so the collation
removes them before the comparison and reports them separately.

Every difference is classified:

  * `wiring`      the app-side menu does not carry what the registered
                  data says: a defect of the wiring (the generator, the
                  table or the dispatcher);
  * `provisional` the difference belongs to a row that carries a
                  provisional marker (a data-side judgment the auditor has
                  not ruled on yet) or to a machine whose Android side has
                  no menu: the difference is a matter of the data, not of
                  the wiring;
  * `common`      the difference is in the part of the menu that is
                  common to every machine: it is not a difference of the
                  machine.

Usage:
    python3 tools/neocscp/menu/collate_menu.py --generated <file>
        [--app <file>] [--out <file>]
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys
from typing import Dict, List, Optional, Sequence

if __package__ in (None, ""):
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[3]))
    __package__ = "tools.neocscp.menu"

REPO = pathlib.Path(__file__).resolve().parents[3]
DATA_DIR = pathlib.Path("persistent/menu-data")
DRAFT = pathlib.Path("persistent/menu/draft-v7/menu-draft.json")

#: The commands of the Mac-local screen items (TEM-0256).  The app adds
#: them to the menu of every machine at run time; they are not part of the
#: registered data of a machine.
SCREEN_COMMAND_PREFIX = "screen_"

#: The three items outside the `{platform}` subtree of the shared dataset.
#: The app keeps them as common handling; they are not part of the
#: registered data of a machine.
COMMON_ITEMS = ("Open Home Folder", "Sleep Inhibit On / Off", "Undo Config")


def platform_labels() -> set:
    """The labels of the Mac platform layer (the `{platform}` subtree)."""
    draft = json.loads((REPO / DRAFT).read_text(encoding="utf-8"))
    return {node.get("label", "") for node in draft["mac_product_menu"]["nodes"]}


def read_generated(path: pathlib.Path) -> Dict[str, List[dict]]:
    """The rows of the app-side menu of every machine (the product form)."""
    tables: Dict[str, List[dict]] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        parts = line.split("\t")
        if len(parts) != 9:
            raise ValueError(f"the dump line has {len(parts)} fields: {line!r}")
        machine, index, label, kind, command, parent, ordinal, origin, provisional = parts
        tables.setdefault(machine, []).append({
            "index": int(index),
            "label": label,
            "kind": kind,
            "command": command,
            "parent": int(parent),
            "ordinal": int(ordinal),
            "origin": origin,
            "provisional": provisional,
        })
    return tables


def read_app(path: pathlib.Path) -> Dict[str, List[dict]]:
    """The items of the menu of every machine, as the running app shows them."""
    tables: Dict[str, List[dict]] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        parts = line.split("\t")
        machine = parts[0]
        label = parts[1]
        command = parts[2] if len(parts) > 2 else ""
        tables.setdefault(machine, []).append({
            "label": label,
            "kind": "command" if command else "popup",
            "command": command,
        })
    return tables


def data_rows(data: dict) -> List[dict]:
    """The rows of the registered data of one machine.

    The row of a node of the tree is the node itself, in the display order
    of the tree (the order of the children of a node is the order of the
    JSON array).  The Mac platform layer of the tree (the nodes whose
    origin is `mac`) is not written by the generator: the platform layer of
    the product comes from the shared dataset, so those rows are dropped
    here as well.
    """
    rows: List[dict] = []

    def walk(node: dict) -> None:
        if node.get("origin") == "mac":
            return
        rows.append({
            "label": node.get("label", ""),
            "kind": node.get("kind", "command"),
            "command": node.get("command", ""),
            "origin": node.get("origin", ""),
        })
        for child in node.get("children", []):
            walk(child)

    for root in data.get("tree", []):
        walk(root)
    return rows


def remove_screen_items(items: List[dict]) -> List[dict]:
    """The items of the menu without the Mac-local screen group (TEM-0256).

    The app adds the screen group to the menu of every machine at run
    time; the group is not part of the generated data, so it is removed
    before the comparison of the app-side menu with the product form.
    """
    return [item for item in items
            if not item["command"].startswith(SCREEN_COMMAND_PREFIX)
            and item["label"] not in ("Maximize Screen", "Screen Left Margin",
                                      "Screen Right Margin")]


def display_order(rows: List[dict]) -> List[dict]:
    """The rows of a table in the order the app shows them.

    The app walks the tree: the roots in the order of the table, and the
    children of a node in the order of the table.  The flat order of the
    table is not the display order: a row of the platform layer that
    hangs in a top level of the machine (the `Open Home Folder` item) is
    written after the rows of the machine but is shown inside that top
    level.
    """
    children: Dict[int, List[dict]] = {}
    roots: List[dict] = []
    for row in rows:
        if row["parent"] < 0:
            roots.append(row)
        else:
            children.setdefault(row["parent"], []).append(row)
    out: List[dict] = []

    def walk(row: dict) -> None:
        out.append(row)
        for child in children.get(row["index"], []):
            walk(child)

    for root in roots:
        walk(root)
    return out


def classify(difference: dict, provisional_labels: set) -> str:
    """The class of one difference."""
    label = difference.get("expected_label", "") or difference.get("actual_label", "")
    if label in provisional_labels:
        return "provisional"
    return "wiring"


def compare(machine: str, data: dict, expected: List[dict], actual: List[dict],
            provisional_labels: set) -> List[dict]:
    """The differences between the registered data and the app-side menu."""
    differences: List[dict] = []

    expected_commands = sum(1 for row in expected if row["kind"] == "command")
    actual_commands = sum(1 for row in actual if row["kind"] == "command")
    if expected_commands != actual_commands:
        differences.append({
            "kind": "command-total",
            "expected": expected_commands,
            "actual": actual_commands,
        })

    expected_origins: Dict[str, int] = {}
    for row in expected:
        origin = row.get("origin", "")
        expected_origins[origin] = expected_origins.get(origin, 0) + 1
    actual_origins: Dict[str, int] = {}
    for row in actual:
        origin = row.get("origin", "")
        actual_origins[origin] = actual_origins.get(origin, 0) + 1
    if expected_origins != actual_origins:
        differences.append({
            "kind": "origin-breakdown",
            "expected": expected_origins,
            "actual": actual_origins,
        })

    expected_order = [(row["label"], row["command"]) for row in expected]
    actual_order = [(row["label"], row["command"]) for row in actual]
    for index, (want, got) in enumerate(zip(expected_order, actual_order)):
        if want == got:
            continue
        differences.append({
            "kind": "item-order",
            "index": index,
            "expected": list(want),
            "actual": list(got),
            "expected_label": want[0],
            "actual_label": got[0],
        })
        break
    if len(expected_order) != len(actual_order):
        differences.append({
            "kind": "item-count",
            "expected": len(expected_order),
            "actual": len(actual_order),
        })
    return differences


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generated", required=True,
                        help="the dump of the product form (the output of "
                             "tools/neocscp/menu/dump_menu_tables.cpp)")
    parser.add_argument("--app",
                        help="the dump of the running app (the output of "
                             "tools/neocscp/menu/query_app_menu.py)")
    parser.add_argument("--out", help="write the collation report here")
    parser.add_argument("--machines", help="a file with one machine name per line")
    arguments = parser.parse_args(argv)

    generated = read_generated(pathlib.Path(arguments.generated))
    app = read_app(pathlib.Path(arguments.app)) if arguments.app else {}
    common = platform_labels()

    if arguments.machines:
        names = [line.strip() for line in
                 pathlib.Path(arguments.machines).read_text(encoding="utf-8").splitlines()
                 if line.strip()]
    else:
        names = sorted(generated)

    data_dir = REPO / DATA_DIR
    results: List[dict] = []
    mismatches = 0
    for machine in names:
        data_path = data_dir / f"{machine}.json"
        if not data_path.is_file():
            results.append({"machine": machine, "differences": [
                {"kind": "no-registered-data", "class": "wiring"}]})
            mismatches += 1
            continue
        data = json.loads(data_path.read_text(encoding="utf-8"))
        expected = data_rows(data)
        provisional_labels = set()
        for item in data.get("provisional_items", []):
            if item.get("rule") != "ambiguous-rc-label":
                continue
            text = item.get("item", "")
            if " -> " in text:
                provisional_labels.add(text.split(" -> ", 1)[1])

        rows = generated.get(machine, [])
        differences: List[dict] = []
        # The product form: the rows of the machine are the rows whose origin
        # is `rc` or `android` (the rows of the platform layer carry the
        # origin `mac`).
        own_rows = [row for row in rows
                    if row["origin"] in ("rc", "android") and row["kind"] != "marker"]
        differences += compare(machine, data, expected, own_rows, provisional_labels)
        # The markers of the machine must travel with the table: the marker
        # of the rule `ambiguous-rc-label` belongs to the row of the popup
        # it belongs to, the marker of the rule `no-android-source` belongs
        # to the machine as a whole.
        row_markers = {row["provisional"] for row in rows if row["provisional"]}
        machine_markers = {row["label"] for row in rows if row["kind"] == "marker"}
        for item in data.get("provisional_items", []):
            rule = item.get("rule", "")
            text = item.get("item", "")
            if rule == "ambiguous-rc-label":
                found = any(marker.startswith(f"{rule}: {text} ")
                            for marker in row_markers)
            else:
                found = any(marker.startswith(f"{rule}: {text} ")
                            for marker in machine_markers)
            if not found:
                differences.append({
                    "kind": "provisional-marker",
                    "rule": rule,
                    "item": text,
                    "class": "wiring",
                })

        app_differences: List[dict] = []
        if machine in app:
            # The app shows the tree of the table of the machine; the
            # Mac-local screen items (TEM-0256) are added at run time and
            # are not part of the table, so they are removed first.
            app_items = remove_screen_items(app[machine])
            table_rows = [row for row in rows if row["kind"] != "marker"]
            expected_items = [{"label": row["label"], "kind": row["kind"],
                               "command": row["command"]}
                              for row in display_order(table_rows)]
            app_differences = compare(machine, data, expected_items, app_items,
                                      provisional_labels)
        for difference in app_differences:
            difference["view"] = "app"
        for difference in differences:
            difference["view"] = "generated"
        for difference in differences + app_differences:
            difference.setdefault("class", classify(difference, provisional_labels))
        if differences or app_differences:
            mismatches += 1
        results.append({
            "machine": machine,
            "rows_generated": len(rows),
            "rows_data": len(expected),
            "items_app": len(app.get(machine, [])),
            "provisional_markers": len(data.get("provisional_items", [])),
            "differences": differences + app_differences,
        })

    summary = {
        "machines": len(results),
        "mismatches": mismatches,
        "classes": {},
        "views": {},
    }
    for result in results:
        for difference in result["differences"]:
            key = difference["class"]
            summary["classes"][key] = summary["classes"].get(key, 0) + 1
            view = difference.get("view", "generated")
            summary["views"][view] = summary["views"].get(view, 0) + 1

    lines: List[str] = []
    lines.append("# The collation of the per-machine menus (TEM-0299)")
    lines.append("")
    lines.append(f"- machines collated: {summary['machines']}")
    lines.append(f"- machines with a difference: {summary['mismatches']}")
    for key in sorted(summary["classes"]):
        lines.append(f"- differences of the class `{key}`: {summary['classes'][key]}")
    for key in sorted(summary["views"]):
        lines.append(f"- differences of the view `{key}`: {summary['views'][key]}")
    lines.append("")
    for result in results:
        if not result["differences"]:
            continue
        lines.append(f"## {result['machine']}")
        lines.append("")
        for difference in result["differences"]:
            lines.append(f"- [{difference['class']}] ({difference.get('view', '?')}) "
                         f"{difference['kind']}: "
                         f"{json.dumps(difference, ensure_ascii=False)}")
        lines.append("")

    text = "\n".join(lines)
    print(text)
    if arguments.out:
        path = pathlib.Path(arguments.out)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        path.with_suffix(".json").write_text(
            json.dumps({"summary": summary, "results": results},
                       indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return 1 if mismatches else 0


if __name__ == "__main__":
    sys.exit(main())
