#!/usr/bin/env python3
"""The product-local menu items of the Mac version (TEM-0294, TEM-0195).

The persistent menu dataset of the shared tree (`persistent/menu/draft-v7/`)
does not know the two product features that were added to the Mac version
after the dataset was frozen:

  * TEM-0195: the `Stretch Mode` popup of the `Display` popup, with its four
    modes (`Dot by Dot`, `Stretch`, `Stretch (Aspect)`, `Fill`);
  * TEM-0194: the `Fullscreen` command of the `Display` popup.

The items were added BY HAND to the two generated translation units of the
product (`mac_menu_data.cpp` and `mac_menu_data_per_machine.cpp`).  A
generator that does not write them therefore DESTROYS them on the next run:
the dataset stays the dataset (it is not changed by this module), and the
generator writes the product-local items of this module after the dataset
rows, exactly as the hand-added rows were.

The rows of this module are the rows of the product, not an interpretation:
the ids, the labels, the commands and the ordinals are the ones the hand
added rows carry.  The parent of every row is an id here; the caller
resolves it to the row index of its own table.

Usage:
    from tools.neocscp.menu.product_local import PRODUCT_LOCAL_NODES
"""

from __future__ import annotations

#: The id of the `Display` popup of the platform layer.
DISPLAY_ID = "mac-menu-node:platform-display"

#: The id of the `Stretch Mode` popup (TEM-0195).
STRETCH_POPUP_ID = "mac-menu-node:platform-display-stretch-mode"

#: The product-local rows, in the order of the product table.
#:
#: `parent_id` is the id of the parent row; `ordinal` is the ordinal of the
#: row among its siblings; `comment` is the comment line the product table
#: carries above the row (the table of the product is the product form, and
#: the comment is part of it).
PRODUCT_LOCAL_NODES = [
    {
        "id": STRETCH_POPUP_ID,
        "label": "Stretch Mode",
        "kind": "popup",
        "command": "",
        "parent_id": DISPLAY_ID,
        "ordinal": 2,
        "comment": None,
    },
    {
        "id": "mac-menu-node:stretch-mode-dot-by-dot",
        "label": "Dot by Dot",
        "kind": "command",
        "command": "stretch_mode_dot_by_dot",
        "parent_id": STRETCH_POPUP_ID,
        "ordinal": 0,
        "comment": None,
    },
    {
        "id": "mac-menu-node:stretch-mode-stretch",
        "label": "Stretch",
        "kind": "command",
        "command": "stretch_mode_stretch",
        "parent_id": STRETCH_POPUP_ID,
        "ordinal": 1,
        "comment": None,
    },
    {
        "id": "mac-menu-node:stretch-mode-stretch-aspect",
        "label": "Stretch (Aspect)",
        "kind": "command",
        "command": "stretch_mode_stretch_aspect",
        "parent_id": STRETCH_POPUP_ID,
        "ordinal": 2,
        "comment": None,
    },
    {
        "id": "mac-menu-node:stretch-mode-fill",
        "label": "Fill",
        "kind": "command",
        "command": "stretch_mode_fill",
        "parent_id": STRETCH_POPUP_ID,
        "ordinal": 3,
        "comment": None,
    },
    {
        "id": "mac-menu-node:fullscreen",
        "label": "Fullscreen",
        "kind": "command",
        "command": "fullscreen_toggle",
        "parent_id": DISPLAY_ID,
        "ordinal": 3,
        "comment": "TEM-0194: the native fullscreen of the window of the host.",
    },
]

#: The product-local menu actions of the Mac version (TEM-0291, TEM-0300).
#:
#: In the persistent Android handler dataset (`persistent/menu/draft-v7/menu-draft.json`),
#: the three items of Host > Input (`ID_INPUT_JOYSTICK0`, `ID_INPUT_JOYSTICK1`,
#: `ID_INPUT_JOYTOKEY`) are not wired for Android, so the generator emits
#: `kUnsupported` for them.  TEM-0291 wired them on Mac; declaring them here
#: keeps the dataset untouched while allowing `generate_macos_menu_actions.py`
#: to reproduce `mac_menu_actions_data.cpp` faithfully.
PRODUCT_LOCAL_ACTIONS = {
    "ID_INPUT_JOYSTICK0": {
        "kind": "kCommand",
        "group": "",
        "value": 0,
        "field": "",
        "predicate": "kNonZero",
        "rule": "kNone",
        "modulus": 0,
        "action": "kNone",
        "argument": 0,
        "effects": [],
        "comments": [
            "TEM-0291: the three items of the Host > Input popup are wired.",
            '"Joystick To Keyboard" is a check item: its check mark follows',
            "`use_joy_to_key` of the core config, and the click opens the in-app",
            "dialog of the conversion (the shape of the original, which opens the",
            "dialog IDD_JOYTOKEY).",
        ],
    },
    "ID_INPUT_JOYSTICK1": {
        "kind": "kCommand",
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
    },
    "ID_INPUT_JOYTOKEY": {
        "kind": "kCheck",
        "group": "",
        "value": 0,
        "field": "use_joy_to_key",
        "predicate": "kNonZero",
        "rule": "kToggle",
        "modulus": 0,
        "action": "kNone",
        "argument": 0,
        "effects": ["kUpdateConfig"],
        "comments": [],
    },
}


def mac_platform_nodes(product: dict):
    """Project the frozen dataset to the current Mac product menu."""
    omitted = {"mac-menu-node:platform-display-filter"}
    for node in product.get("nodes", []):
        if node["id"] in omitted or node.get("parent_id") in omitted:
            omitted.add(node["id"])
            continue
        # TEM-0356: sleep prevention belongs to the Mac platform menu.
        # Copy the row so the persistent dataset and command semantics stay intact.
        if node["id"] == "mac-menu-node:sleep-inhibit":
            node = dict(node, parent_id="mac-menu-node:platform-root", ordinal=3)
        yield node
