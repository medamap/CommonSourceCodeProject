"""Derive the Windows (MSVC) build plan of one machine and emit it as JSON.

TEM-0420 slice 1.  The single source of truth is the same mechanical
derivation the mac build uses (tools/neocscp/machine_plan.py): the
source composition and the preprocessor definitions of a machine come
from ``vc++2017/{machine}.vcxproj`` and ``src/vm/{machine}``, and the
config translation unit comes from the pass 1 generated artifacts
(NeoCSCP/src/wasm/{machine}/src/).  Nothing here names a machine
besides the default; no source list is copied into this file.

The Windows frontend set of slice 1 is the platform-independent part
of the mac frontend list (MAC_NEO_SOURCES minus the entries under
NeoCSCP/platform/): the render backend, the shared gui, and the shared
src/ modules.  The Windows-only frontend (window, input, sound, main)
is added in step 2.

Usage (invoked by CMakeLists.txt at configure time)::

    python3 win_plan.py --machine x1turbo --prelude-dir <dir> --cmake-out <file>

The MSVC config prelude is written into --prelude-dir, the plan is
printed to stdout as JSON, and the same plan is written to --cmake-out
as a CMake fragment (set() commands) for include().  All repo-relative
paths use forward slashes (CMake accepts them on Windows).
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path
from typing import Dict, List

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))

from tools.neocscp.machine_plan import PlanError, build_machine_plan  # noqa: E402
from tools.neocscp.mac_app_bundle import MAC_NEO_SOURCES  # noqa: E402

WIN_COMPAT_INCLUDE = "NeoCSCP/platform/windows/compat/include"
WIN_OSD_PRELUDE = "NeoCSCP/platform/windows/compat/include/neo_win_core_osd.h"

# Slice 1 compiles the platform-independent part only.  The rule is
# mechanical: every mac frontend entry outside NeoCSCP/platform/.
WIN_COMMON_SOURCES = tuple(
    source for source in MAC_NEO_SOURCES
    if not source.startswith("NeoCSCP/platform/")
)

# Windows-only frontend sources (step 2).  Two groups with different
# compile conditions (see CMakeLists.txt):
# - neutral: core-facing translation units, compiled with the same neutral
#   conditions as the core (/U_WIN32, the OSD prelude, the generated config
#   prelude and the device set header force-included, the bridge defines).
#   They reach into the core through win_core_bridge.hpp and never include
#   windows.h (the native backends hide behind win_os_api.hpp).
# - native: real Win32 translation units, compiled with the compiler _WIN32.
#   They include no core header.
WIN_NEUTRAL_SOURCES = (
    "NeoCSCP/platform/windows/win_core_osd.cpp",
    "NeoCSCP/platform/windows/win_vm.cpp",
    "NeoCSCP/platform/windows/win_key.cpp",
    "NeoCSCP/platform/windows/win_sound.cpp",
    "NeoCSCP/platform/windows/win_vm_device_catalog.cpp",
    "NeoCSCP/platform/windows/win_main.cpp",
)
WIN_NATIVE_SOURCES = (
    "NeoCSCP/platform/windows/win_grpc_server.cpp",
    "NeoCSCP/platform/windows/win_mailbox.cpp",
    "NeoCSCP/platform/windows/win_os_audio.cpp",
    "NeoCSCP/platform/windows/win_os_console.cpp",
    "NeoCSCP/platform/windows/win_os_thread.cpp",
    "NeoCSCP/platform/windows/win_os_window.cpp",
)

# Kept for plan compatibility: the frontend_sources of the plan stay the
# platform-independent part only (rendered into NEOWIN_COMMON_SOURCES).
# The Windows-only groups above travel as their own plan keys.
WIN_PLATFORM_SOURCES: tuple = ()

# Same override as the mac build (MAC_CORE_DEFINES): the neutral core
# reaches `_ftprintf -> printf` through src/common.h itself, but that
# mapping is wrong for the FILE* calls (src/fileio.cpp), so the command
# line wins with fprintf, exactly like mac.
WIN_CORE_DEFINES = ("-D_ftprintf=fprintf",)

# Same set as the mac build (MAC_CORE_UNDEFINES).  _WIN32 stays
# undefined for the core on purpose: the native src/emu.h branch would
# include src/win32/osd.h, whose DirectX 9 SDK headers a stock
# Visual Studio 2022 does not ship.  See neo_win_core_osd.h.
WIN_CORE_UNDEFINES = (
    "-U_USE_AGAR",
    "-U_USE_QT",
    "-UUSE_SHARED_DLL",
    "-U__ANDROID__",
    "-U_WIN32",
)

# build_machine_plan() always appends the mac marker below; the Windows
# plan carries the axis-correct marker instead.  Nothing in the slice 1
# translation units reads either marker yet (the Windows bridge of
# step 2 will read the Windows one).
MAC_GENERATED_MARKER = "-DNEO_MAC_GENERATED_CONFIG=1"
WIN_GENERATED_MARKER = "-DNEO_WIN_GENERATED_CONFIG=1"


def to_msvc(flag: str) -> str:
    """Convert a -D/-U flag of the plan to the MSVC /D//U form."""
    if flag.startswith("-D"):
        return "/D" + flag[2:]
    if flag.startswith("-U"):
        return "/U" + flag[2:]
    raise ValueError(f"not a -D/-U flag: {flag}")


def write_config_prelude(machine: str, header: str, dest_dir: Path) -> str:
    """Write the MSVC config prelude of a machine (mirrors the mac one).

    The prelude puts the generated config header of the machine in
    front of the protected core: the generated config defines
    ``_CONFIG_H_``, so the legacy ``src/config.h`` contributes nothing.
    The MSVC warning push/pop replaces the mac `#pragma clang`
    suppressions; the _CONFIG_H_ check is kept verbatim.
    """
    dest_dir.mkdir(parents=True, exist_ok=True)
    prelude = dest_dir / f"neo_win_core_config_{machine}.h"
    resolved_header = (ROOT / header).resolve()
    relative_header = os.path.relpath(resolved_header, prelude.parent.resolve())
    # A quoted #include with backslashes still resolves on MSVC, but
    # forward slashes keep the file identical on every host.
    relative_header = relative_header.replace("\\", "/")
    prelude.write_text(
        "\n".join([
            "#ifndef _NEO_CSCP_WIN_CORE_CONFIG_H_",
            "#define _NEO_CSCP_WIN_CORE_CONFIG_H_",
            "",
            "#ifdef _MSC_VER",
            "#pragma warning(push, 0)",
            "#endif",
            f'#include "{relative_header}"',
            "#ifdef _MSC_VER",
            "#pragma warning(pop)",
            "#endif",
            "",
            "#ifndef _CONFIG_H_",
            '#error "Generated config.h failed to define _CONFIG_H_"',
            "#endif",
            "",
            "#define NEO_WIN_USING_GENERATED_CONFIG 1",
            f'#define NEO_WIN_GENERATED_CONFIG_PATH "{header}"',
            "",
            "#endif",
            "",
        ]),
        encoding="utf-8",
    )
    return prelude.resolve().as_posix()


def win_machine_plan(root: Path, machine: str):
    """Derive the build plan of a machine for the Windows frontend."""
    return build_machine_plan(
        root,
        machine,
        (*WIN_COMMON_SOURCES, *WIN_PLATFORM_SOURCES),
        (),
        mac_defines=WIN_CORE_DEFINES,
        mac_undefines=WIN_CORE_UNDEFINES,
        compat_include=WIN_COMPAT_INCLUDE,
    )


def plan_dict(plan, config_prelude: str) -> Dict[str, object]:
    """Convert a MachinePlan to the JSON the CMakeLists consumes."""
    defines: List[str] = []
    for token in plan.defines:
        if token == MAC_GENERATED_MARKER:
            token = WIN_GENERATED_MARKER
        defines.append(to_msvc(token))
    bridge: List[str] = []
    for token in plan.bridge_defines:
        if token == MAC_GENERATED_MARKER:
            token = WIN_GENERATED_MARKER
        bridge.append(to_msvc(token))
    config = plan.config
    return {
        "machine": plan.machine,
        "device_name": plan.device_name,
        "config_name": plan.config_name,
        "defines": defines,
        "bridge_defines": bridge,
        "undefines": [to_msvc(token) for token in plan.undefines],
        "core_sources": list(plan.core_sources),
        "vm_sources": list(plan.vm_sources),
        "config_source": config.source if config else None,
        "config_header": config.header if config else None,
        "config_include_dir": config.include_dir if config else None,
        "device_header": config.device_header if config else None,
        "common_sources": list(plan.frontend_sources),
        "neutral_sources": list(WIN_NEUTRAL_SOURCES),
        "native_sources": list(WIN_NATIVE_SOURCES),
        "frontend_excluded": dict(plan.frontend_excluded),
        "compat_include": WIN_COMPAT_INCLUDE,
        "osd_prelude": WIN_OSD_PRELUDE,
        "config_prelude": config_prelude,
        "resource_script": plan.resource_script,
    }


def _cmake_str(value: object) -> str:
    return '"{}"'.format(str(value).replace("\\", "\\\\").replace('"', '\\"'))


def write_cmake_fragment(record: Dict[str, object], path: Path) -> None:
    """Write the plan as a CMake fragment for include()."""
    lines = [
        "# Generated by win_plan.py (TEM-0420).  Do not edit.",
        f"set(NEOWIN_MACHINE {_cmake_str(record['machine'])})",
        f"set(NEOWIN_DEVICE_NAME {_cmake_str(record['device_name'])})",
        f"set(NEOWIN_CONFIG_NAME {_cmake_str(record['config_name'])})",
    ]
    for key in ("defines", "undefines", "bridge_defines", "core_sources",
                "common_sources", "neutral_sources", "native_sources"):
        values = " ".join(_cmake_str(item) for item in record[key])  # type: ignore[union-attr]
        lines.append(f"set(NEOWIN_{key.upper()} {values})")
    for key in ("config_source", "config_include_dir", "device_header",
                "compat_include", "osd_prelude", "config_prelude"):
        lines.append(f"set(NEOWIN_{key.upper()} {_cmake_str(record[key])})")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", default="x1turbo")
    parser.add_argument("--prelude-dir", required=True)
    parser.add_argument("--cmake-out", required=True)
    args = parser.parse_args(argv)

    try:
        plan = win_machine_plan(ROOT, args.machine)
    except (PlanError, FileNotFoundError, ValueError) as exc:
        print(f"win_plan: {exc}", file=sys.stderr)
        return 1
    if plan.config is None:
        print(f"win_plan: {args.machine}: no config plan", file=sys.stderr)
        return 1
    config_prelude = write_config_prelude(
        plan.machine, str(plan.config.header), Path(args.prelude_dir))
    record = plan_dict(plan, config_prelude)
    write_cmake_fragment(record, Path(args.cmake_out))
    print(json.dumps(record, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
