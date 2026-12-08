"""The unified machine ini of a machine (TEM-0242).

The boss abolished the ``config/`` folder on 2026-12-05: the settings of the
emulator and the ``[home]`` record live in ONE file, the ``{machine}.ini``
that sits next to the ``{machine}.app`` bundle.  The launcher passes that
one file to the app (as ``--config`` and as ``--home-ini``).

This module builds the content of that file:

  * the ``[mac]`` section (the settings of the Mac shell: the window, the
    menu, the font, the thresholds);
  * the ``[home]`` section (the folder of the home of the machine);
  * the settings of the emulator (every other section), taken from the
    template of the machine (``NeoCSCP/config/{machine}.ini``) when the
    checkout has one.

The font of the menu is named with a path that is relative to the bundle
(``font/DotGothic16-Regular.ttf``): the bundle carries the font, so the app
needs no file of the checkout to draw its menu.
"""

from __future__ import annotations

import re
from pathlib import Path
from typing import Dict, List, Optional, Tuple

#: The path of the font of the menu inside the bundle (relative to
#: ``Contents/Resources``).  The app resolves a relative path against the
#: resources of its own bundle.
BUNDLE_FONT_PATH = "font/DotGothic16-Regular.ttf"

#: The settings of the Mac shell that the built ini carries when the
#: checkout has no template for the machine.
DEFAULT_SHELL_SETTINGS: Tuple[Tuple[str, str], ...] = (
    ("menu_enabled", "true"),
    ("menu_font_path", BUNDLE_FONT_PATH),
    ("menu_locale", "en"),
    ("menu_pixel_size", "16"),
    ("render_backend", "auto"),
    ("fullscreen", "false"),
    ("window_scale", "1"),
    ("dialog_threshold_gui", "1"),
    ("dialog_threshold_headless", "0"),
    ("sleep_inhibit", "true"),
    ("show_fps", "true"),
)

#: The keys of the [mac] section that the built ini always carries.
SHELL_KEYS = (
    "machine", "window_width", "window_height", "window_scale", "window_x",
    "window_y", "fullscreen", "render_backend", "display_filter", "ui_locale",
    "menu_enabled", "menu_font_path", "menu_locale", "menu_pixel_size",
    "dialog_threshold_gui", "dialog_threshold_headless", "sleep_inhibit",
    "show_fps", "process_nice",
)


def parse_ini(text: str) -> List[Tuple[str, List[Tuple[str, str]]]]:
    """Parse an ini file into an ordered list of (section, [(key, value)]).

    A key that appears before any section belongs to the section ``""``.
    """
    sections: List[Tuple[str, List[Tuple[str, str]]]] = []
    index: Dict[str, int] = {}
    current = ""
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith((";", "#")):
            continue
        if line.startswith("["):
            close = line.find("]")
            if close < 0:
                continue
            current = line[1:close].strip()
            if current not in index:
                index[current] = len(sections)
                sections.append((current, []))
            continue
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        if current not in index:
            index[current] = len(sections)
            sections.append((current, []))
        sections[index[current]][1].append((key.strip(), value.strip()))
    return sections


def render_ini(sections: List[Tuple[str, List[Tuple[str, str]]]]) -> str:
    """Render the sections back into the text of an ini file."""
    lines: List[str] = []
    for name, entries in sections:
        if name:
            lines.append(f"[{name}]")
        for key, value in entries:
            lines.append(f"{key} = {value}")
        if name:
            lines.append("")
    return "\n".join(lines).rstrip("\n") + "\n"


def _blank_checkout_paths(
    entries: List[Tuple[str, str]],
    root: Path,
) -> List[Tuple[str, str]]:
    """Drop the values that name a path of the checkout.

    A built ini must not carry a path of the build machine: the distribution
    runs on the machine of the user, where those paths do not exist.
    """
    prefix = root.as_posix()
    result: List[Tuple[str, str]] = []
    for key, value in entries:
        if value.startswith(prefix):
            result.append((key, ""))
            continue
        result.append((key, value))
    return result


def unified_machine_ini(
    machine: str,
    root: Path,
    template: Optional[Path] = None,
    home: str = "",
) -> str:
    """The content of the unified ``{machine}.ini`` of a machine.

    ``template`` is the settings file of the machine of the checkout
    (``NeoCSCP/config/{machine}.ini``); when it is missing the ini carries
    the settings of the shell only and the settings of the emulator are the
    generated defaults of the machine.
    """
    root = Path(root)
    sections: List[Tuple[str, List[Tuple[str, str]]]] = []
    if template is not None and Path(template).is_file():
        sections = parse_ini(Path(template).read_text(encoding="utf-8", errors="replace"))

    shell: Dict[str, str] = {}
    others: List[Tuple[str, List[Tuple[str, str]]]] = []
    for name, entries in sections:
        if name == "mac":
            for key, value in entries:
                shell[key] = value
            continue
        if name == "home":
            continue
        others.append((name, _blank_checkout_paths(entries, root)))

    shell.setdefault("machine", machine)
    for key, value in DEFAULT_SHELL_SETTINGS:
        shell.setdefault(key, value)
    # The font of the menu lives in the bundle: the path is relative to it.
    shell["menu_font_path"] = BUNDLE_FONT_PATH

    result: List[Tuple[str, List[Tuple[str, str]]]] = [
        ("mac", [(key, shell[key]) for key in SHELL_KEYS if key in shell]),
        ("home", [("folder", home)]),
    ]
    result.extend(others)
    return render_ini(result)


def write_unified_machine_ini(
    machine: str,
    root: Path,
    destination: Path,
    template: Optional[Path] = None,
    home: str = "",
) -> Path:
    """Write the unified ``{machine}.ini`` of a machine to ``destination``."""
    destination = Path(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(
        unified_machine_ini(machine, root, template=template, home=home),
        encoding="utf-8",
    )
    return destination
