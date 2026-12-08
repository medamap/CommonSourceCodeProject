#!/usr/bin/env python3
"""The real-app menu query of the machines (TEM-0299).

The app prints the items of the menu of the running machine when the
environment variable `NEO_CSCP_MENU_DUMP` is set (the verification seam of
TEM-0248: `dump_menu_of_machine` of `mac_shell.cpp`).  This tool runs the
built app once per machine and collects the dump, so the menu the app
really shows is compared with the registered data of the machine.

The menu of the app is chosen by the name of the machine
(`mac_menu_nodes_per_machine(machine)`), so one built app answers for
every machine: the query passes the name of the machine on the command
line, exactly as the launcher of a bundle does.

Usage:
    python3 tools/neocscp/menu/query_app_menu.py --app <binary> --ini <ini>
        [--machines <file>] [--out <file>] [--timeout <seconds>]
"""

from __future__ import annotations

import argparse
import os
import pathlib
import selectors
import subprocess
import sys
import time
from typing import Dict, List, Optional, Sequence

if __package__ in (None, ""):
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[3]))
    __package__ = "tools.neocscp.menu"

REPO = pathlib.Path(__file__).resolve().parents[3]
DATA_DIR = pathlib.Path("persistent/menu-data")


def query(app: pathlib.Path, ini: pathlib.Path, machine: str,
          expected: int, timeout: float) -> List[str]:
    """The items of the menu of the machine, as the app prints them."""
    env = dict(os.environ)
    env["NEO_CSCP_MENU_DUMP"] = "1"
    process = subprocess.Popen(
        [str(app), "--machine", machine, "--config", str(ini)],
        stderr=subprocess.PIPE, stdout=subprocess.DEVNULL, env=env, text=True)
    selector = selectors.DefaultSelector()
    selector.register(process.stderr, selectors.EVENT_READ)
    lines: List[str] = []
    started = time.time()
    try:
        while time.time() - started < timeout:
            for key, _ in selector.select(timeout=0.2):
                data = key.fileobj.readline()
                if not data:
                    continue
                text = data.rstrip("\n")
                if text.startswith("menu item:"):
                    lines.append(text[len("menu item:"):].strip())
            if expected and len(lines) >= expected:
                # The dump is complete: the app prints the whole tree in
                # one go and flushes it at the end.
                time.sleep(0.4)
                break
    finally:
        selector.close()
        try:
            process.kill()
            process.wait(timeout=5)
        except Exception:
            pass
    return lines


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", required=True, help="the binary of the built app")
    parser.add_argument("--ini", required=True, help="the ini of the app")
    parser.add_argument("--machines", help="a file with one machine name per line")
    parser.add_argument("--out", required=True,
                        help="the dump file (one line per item)")
    parser.add_argument("--timeout", type=float, default=30.0)
    parser.add_argument("--counts",
                        help="a file with the number of the items of every "
                             "machine (the dump of the product form); the "
                             "query of a machine stops as soon as the whole "
                             "menu is dumped")
    arguments = parser.parse_args(argv)

    names: List[str]
    if arguments.machines:
        names = [line.strip() for line in
                 pathlib.Path(arguments.machines).read_text(encoding="utf-8").splitlines()
                 if line.strip()]
    else:
        names = sorted(path.stem for path in (REPO / DATA_DIR).glob("*.json"))

    counts: Dict[str, int] = {}
    if arguments.counts:
        for line in pathlib.Path(arguments.counts).read_text(encoding="utf-8").splitlines():
            if not line.strip():
                continue
            machine, count = line.rsplit("\t", 1)
            counts[machine] = int(count)

    out = pathlib.Path(arguments.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open("w", encoding="utf-8") as handle:
        for machine in names:
            items = query(pathlib.Path(arguments.app), pathlib.Path(arguments.ini),
                          machine, counts.get(machine, 0), arguments.timeout)
            for item in items:
                handle.write(f"{machine}\t{item}\n")
            print(f"{machine}: {len(items)} items", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
