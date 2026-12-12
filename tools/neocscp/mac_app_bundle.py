"""Build and package NeoCSCP macOS bare executables and .app bundles.

Keeps the bare executable build path intact for fixtures and tests while
producing a proper macOS .app bundle whose CFBundleIconFile and .icns resource
are mechanically derived from src/res/{machine}.rc (IDI_ICON1 -> .ico).

The production shape of the x1turbo app is Universal 2 (TEM-0169): one
distribution artifact that carries both an x86_64 slice (minimum macOS 10.15)
and an arm64 slice (minimum macOS 11.0).  The build procedure is
build_x1turbo_universal2(): per-slice compile with the slice's own
MACOSX_DEPLOYMENT_TARGET -> lipo -create -> codesign -> mechanical slice
verification (lipo -info for the fat header, otool LC_BUILD_VERSION /
LC_VERSION_MIN_MACOSX for the per-slice minimum OS).
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import plistlib
import re
import shutil
import stat
import subprocess
import sys
from datetime import datetime, timezone
import xml.etree.ElementTree as ET
from pathlib import Path, PureWindowsPath
from typing import Dict, List, Optional, Sequence, Tuple

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
    from neocscp.mac_app_icon import (
        convert_machine_icon,
        resolve_icon_from_rc,
        sha256_file,
    )
    from neocscp.machine_ini import write_unified_machine_ini
    from neocscp.machine_plan import GENERATED_CONFIG_HEADER, vcxproj_sources
else:
    from .mac_app_icon import (
        convert_machine_icon,
        resolve_icon_from_rc,
        sha256_file,
    )
    from .machine_ini import write_unified_machine_ini
    from .machine_plan import GENERATED_CONFIG_HEADER, vcxproj_sources


X1TURBO_CORE_SOURCES: Sequence[str] = (
    "src/common.cpp",
    "src/emu.cpp",
    "src/fifo.cpp",
    "src/fileio.cpp",
    "src/debugger.cpp",
    "src/vm/ay_3_891x.cpp",
    "src/vm/datarec.cpp",
    "src/vm/disk.cpp",
    "src/vm/event.cpp",
    "src/vm/fmgen/fmgen.cpp",
    "src/vm/fmgen/fmtimer.cpp",
    "src/vm/fmgen/opm.cpp",
    "src/vm/fmgen/opna.cpp",
    "src/vm/fmgen/psg.cpp",
    "src/vm/harddisk.cpp",
    "src/vm/hd46505.cpp",
    "src/vm/i8255.cpp",
    "src/vm/io.cpp",
    "src/vm/mb8877.cpp",
    "src/vm/mcs48.cpp",
    "src/vm/midi.cpp",
    "src/vm/mz1p17.cpp",
    "src/vm/noise.cpp",
    "src/vm/pcm8bit.cpp",
    "src/vm/prnfile.cpp",
    "src/vm/scsi_dev.cpp",
    "src/vm/scsi_hdd.cpp",
    "src/vm/scsi_host.cpp",
    "src/vm/upd1990a.cpp",
    "src/vm/x1/cz8rb.cpp",
    "src/vm/x1/display.cpp",
    "src/vm/x1/emm.cpp",
    "src/vm/x1/floppy.cpp",
    "src/vm/x1/iobus.cpp",
    "src/vm/x1/joystick.cpp",
    "src/vm/x1/keyboard.cpp",
    "src/vm/x1/memory.cpp",
    "src/vm/x1/mouse.cpp",
    "src/vm/x1/psub.cpp",
    "src/vm/x1/sasi.cpp",
    "src/vm/x1/sub.cpp",
    "src/vm/x1/x1.cpp",
    "src/vm/ym2151.cpp",
    "src/vm/z80.cpp",
    "src/vm/z80ctc.cpp",
    "src/vm/z80dma.cpp",
    "src/vm/z80sio.cpp",
)

MAC_NEO_SOURCES: Sequence[str] = (
    "NeoCSCP/render/pixel.cpp",
    "NeoCSCP/render/backend.cpp",
    "NeoCSCP/render/direct.cpp",
    "NeoCSCP/render/switch.cpp",
    "NeoCSCP/src/media/media_catalog.cpp",
    "NeoCSCP/src/media/media_manager.cpp",
    "NeoCSCP/src/mailbox/mailbox_ops.cpp",
    "NeoCSCP/src/semantic/semantic_decoder.cpp",
    "NeoCSCP/gui/menu_view.cpp",
    "NeoCSCP/gui/paint.cpp",
    "NeoCSCP/gui/board_view.cpp",
    "NeoCSCP/gui/board_input.cpp",
    "NeoCSCP/gui/input.cpp",
    "NeoCSCP/gui/layout.cpp",
    "NeoCSCP/gui/icons_wallpaper.cpp",
    "NeoCSCP/gui/media_picker.cpp",
    "NeoCSCP/src/menu/menu_actions.cpp",
    "NeoCSCP/src/input/input_router.cpp",
    "NeoCSCP/src/input/legacy_key_bridge.cpp",
    "NeoCSCP/platform/mac/osd_input.cpp",
    "NeoCSCP/platform/mac/osd_sound.cpp",
    "NeoCSCP/platform/mac/mac_layout.cpp",
    "NeoCSCP/platform/mac/mac_board_view.cpp",
    "NeoCSCP/platform/mac/mac_icons_wallpaper.cpp",
    "NeoCSCP/platform/mac/osd_screen.cpp",
    "NeoCSCP/platform/mac/software_surface.cpp",
    "NeoCSCP/platform/mac/mac_config.cpp",
    "NeoCSCP/platform/mac/mac_home.cpp",
    "NeoCSCP/platform/mac/mac_locale_appkit.mm",
    "NeoCSCP/platform/mac/mac_strings.cpp",
    "NeoCSCP/platform/mac/mac_home_appkit.mm",
    "NeoCSCP/platform/mac/mac_home_assets.cpp",
    "NeoCSCP/platform/mac/mac_assets_appkit.mm",
    "NeoCSCP/platform/mac/mac_vm.cpp",
    "NeoCSCP/platform/mac/mac_vm_device_catalog.cpp",
    "NeoCSCP/platform/mac/mac_vm_x1.cpp",
    "NeoCSCP/platform/mac/mac_joystick.cpp",
    "NeoCSCP/platform/mac/mac_core_osd.cpp",
    "NeoCSCP/platform/mac/mac_step.cpp",
    "NeoCSCP/platform/mac/mac_cp_base.cpp",
    "NeoCSCP/platform/mac/mac_cp_common_ops.cpp",
    "NeoCSCP/platform/mac/mac_cp_observe.cpp",
    "NeoCSCP/platform/mac/mac_cp_control.cpp",
    "NeoCSCP/platform/mac/mac_cp_media.cpp",
    "NeoCSCP/platform/mac/mac_cp_device_catalog.cpp",
    "NeoCSCP/platform/mac/mac_cp_raw_catalog.cpp",
    "NeoCSCP/platform/mac/mac_cp_vblank.cpp",
    "NeoCSCP/platform/mac/mac_events.cpp",
    "NeoCSCP/platform/mac/mac_events_gui.cpp",
    "NeoCSCP/platform/mac/mac_events_board.cpp",
    "NeoCSCP/platform/mac/mac_menu_data.cpp",
    "NeoCSCP/platform/mac/mac_menu_data_per_machine.cpp",
    "NeoCSCP/platform/mac/mac_menu_config.cpp",
    "NeoCSCP/platform/mac/mac_menu_actions.cpp",
    "NeoCSCP/platform/mac/mac_menu_actions_data.cpp",
    "NeoCSCP/platform/mac/mac_menu_view.cpp",
    "NeoCSCP/platform/mac/mac_media.cpp",
    "NeoCSCP/platform/mac/mac_state.cpp",
    "NeoCSCP/platform/mac/mac_shell.cpp",
)

MAC_MM_SOURCES: Sequence[str] = (
    "NeoCSCP/render/metal.mm",
    "NeoCSCP/platform/mac/metal_present.mm",
    "NeoCSCP/platform/mac/cg_present.mm",
    "NeoCSCP/platform/mac/present_chain.mm",
    "NeoCSCP/platform/mac/present_host_appkit.mm",
    "NeoCSCP/platform/mac/mac_switch.mm",
    "NeoCSCP/platform/mac/mac_events_appkit.mm",
    "NeoCSCP/platform/mac/mac_menu_font.mm",
    "NeoCSCP/platform/mac/osd_sound_coreaudio.mm",
    "NeoCSCP/platform/mac/mac_host_pads.mm",
    "NeoCSCP/platform/mac/mac_main.mm",
)

MAC_FRAMEWORKS: Sequence[str] = (
    "-framework", "Foundation",
    "-framework", "Metal",
    "-framework", "Cocoa",
    "-framework", "QuartzCore",
    "-framework", "CoreVideo",
    "-framework", "CoreText",
    "-framework", "CoreGraphics",
    "-framework", "AudioToolbox",
    "-framework", "IOKit",
)

# Universal 2 slices of the x1turbo app (TEM-0169, boss decision 2026-12-01:
# one distribution artifact, x86_64 minimum macOS 10.15, arm64 minimum 11.0).
# The x86_64 floor is std::filesystem (introduced in macOS 10.15); 10.14 does
# not compile (measured in TEM-0157).
UNIVERSAL2_SLICES: Sequence[tuple] = (
    ("x86_64", "10.15"),
    ("arm64", "11.0"),
)


def _run_checked(
    cmd: Sequence[str],
    log_lines: Optional[List[str]] = None,
    env: Optional[Dict[str, str]] = None,
) -> None:
    if log_lines is not None:
        log_lines.append("+ " + " ".join(cmd))
    proc = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if log_lines is not None:
        if proc.stdout:
            log_lines.append(proc.stdout.rstrip())
        if proc.stderr:
            log_lines.append(proc.stderr.rstrip())
    if proc.returncode != 0:
        raise RuntimeError(
            f"command failed (rc={proc.returncode}): {' '.join(cmd)}\n"
            f"stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}"
        )


def _target_flags(arch: Optional[str], min_macos: Optional[str]) -> List[str]:
    """Compile flags and environment for one Universal 2 slice."""
    flags: List[str] = []
    if arch:
        flags += ["-arch", arch]
    if min_macos:
        flags += [f"-mmacosx-version-min={min_macos}"]
    return flags


def _target_env(min_macos: Optional[str]) -> Optional[Dict[str, str]]:
    if not min_macos:
        return None
    env = dict(os.environ)
    env["MACOSX_DEPLOYMENT_TARGET"] = min_macos
    return env


def resolve_device_name(machine: str, root: Path) -> str:
    """Resolve DEVICE_NAME from the machine's vcxproj through vm.h."""
    project = root / "vc++2017" / f"{machine}.vcxproj"
    if not project.is_file():
        raise FileNotFoundError(f"{project}: use the name of a concrete vcxproj build target")
    declaration_path = ".//{*}ItemDefinitionGroup/{*}ClCompile/{*}PreprocessorDefinitions"
    declarations = ET.parse(project).iterfind(declaration_path)
    configurations = {
        tuple(sorted(
            token for part in (declaration.text or "").split(";")
            if (token := part.strip()) and not token.startswith(("%(", "$("))
        ))
        for declaration in declarations
    }
    names = set()
    for defines in sorted(configurations):
        command = [
            "clang++", "-dM", "-E", "-x", "c++", *[f"-D{value}" for value in defines],
            "-I", str(root / "NeoCSCP/platform/mac/compat/include"),
            str(root / "src/vm/vm.h"),
        ]
        macros = subprocess.run(command, check=True, stdout=subprocess.PIPE, text=True)
        match = re.search(r'^#define DEVICE_NAME ("(?:[^"\\]|\\.)+")$', macros.stdout, re.M)
        if match is None:
            raise ValueError(f"{project}: no DEVICE_NAME for definitions {defines}")
        names.add(json.loads(match[1]))
    if len(names) != 1:
        raise ValueError(f"{project}: expected a single DEVICE_NAME, found {sorted(names)}")
    return names.pop()


def _resolve_icon_target(machine: str, root: Path, rc_dir: Path) -> str:
    if (rc_dir / f"{machine}.rc").is_file():
        return machine
    # Some build targets share the same resource script.
    project = root / "vc++2017" / f"{machine}.vcxproj"
    resources = {
        rc.stem
        for resource in ET.parse(project).iterfind(".//{*}ResourceCompile[@Include]")
        if (rc := PureWindowsPath(resource.attrib["Include"])).suffix.lower() == ".rc"
        and (rc_dir / rc.name).is_file()
    }
    if len(resources) != 1:
        raise ValueError(f"{project}: expected one resource script in {rc_dir}, found {sorted(resources)}")
    return resources.pop()


MAC_COMPAT_INCLUDE = "NeoCSCP/platform/mac/compat/include"
MAC_OSD_PRELUDE = "NeoCSCP/platform/mac/compat/include/neo_mac_core_osd.h"
MAC_CONFIG_PRELUDE = "NeoCSCP/platform/mac/compat/include/neo_mac_core_config.h"
MAC_CORE_DEFINES: Sequence[str] = ("-D_ftprintf=fprintf",)
MAC_CORE_UNDEFINES: Sequence[str] = (
    "-U_USE_AGAR",
    "-U_USE_QT",
    "-UUSE_SHARED_DLL",
    "-U__ANDROID__",
    "-U_WIN32",
)


def mac_machine_plan(root: Path, machine: str):
    """Derive the build plan of a machine for the mac frontend."""
    from .machine_plan import build_machine_plan

    return build_machine_plan(
        root,
        machine,
        MAC_NEO_SOURCES,
        MAC_MM_SOURCES,
        mac_defines=MAC_CORE_DEFINES,
        mac_undefines=MAC_CORE_UNDEFINES,
        compat_include=MAC_COMPAT_INCLUDE,
    )


def _config_prelude(plan, root: Path, work_dir: Optional[Path]) -> Optional[str]:
    """Return the force included config prelude of a machine.

    The prelude puts the config header of the machine in front of the
    protected core: the generated config of the pass 1 pipeline defines
    ``_CONFIG_H_``, so the legacy ``src/config.h`` of the core contributes
    nothing.  The prelude is written per machine (the config header of the
    repository is the one of a single machine, so it is not used here) and it
    carries the warning suppressions of the core headers, exactly like the
    bridge of the port does.
    """
    config = plan.config
    if config is None or config.mode != "generated":
        return None
    if work_dir is None:
        raise ValueError(
            f"{plan.machine}: a generated config needs a prelude directory")
    work_dir.mkdir(parents=True, exist_ok=True)
    prelude = work_dir / f"neo_mac_core_config_{plan.machine}.h"
    header = (root / config.header).resolve()
    # The prelude is included by path, so the config header is reached with a
    # path that is relative to the prelude itself.
    relative_header = os.path.relpath(header, prelude.parent.resolve())
    prelude.write_text(
        "\n".join([
            "#ifndef _NEO_CSCP_MAC_CORE_CONFIG_H_",
            "#define _NEO_CSCP_MAC_CORE_CONFIG_H_",
            "",
            "#pragma clang diagnostic push",
            '#pragma clang diagnostic ignored "-Wunused-parameter"',
            '#pragma clang diagnostic ignored "-Wunused-variable"',
            '#pragma clang diagnostic ignored "-Wunused-function"',
            '#pragma clang diagnostic ignored "-Wheader-guard"',
            '#pragma clang diagnostic ignored "-Wdeprecated-declarations"',
            '#pragma clang diagnostic ignored "-Wsign-compare"',
            f'#include "{relative_header}"',
            "#pragma clang diagnostic pop",
            "",
            "#ifndef _CONFIG_H_",
            '#error "Generated config.h failed to define _CONFIG_H_"',
            "#endif",
            "",
            "#define NEO_MAC_USING_GENERATED_CONFIG 1",
            f'#define NEO_MAC_GENERATED_CONFIG_PATH "{config.header}"',
            "",
            "#endif",
            "",
        ]),
        encoding="utf-8",
    )
    return prelude.as_posix()


def frontend_compile_flags(plan) -> List[str]:
    """Return the flags of the frontend compilation of a machine.

    The frontend of a machine is compiled in the environment of that machine:
    its definitions (the machine selector and the device defaults of the
    core), the include paths of the core and the device set of the machine.
    The config of the core is reached through the bridge, which includes the
    generated config header of the machine (the path comes from the plan).
    """
    config = plan.config
    flags: List[str] = ["-fno-operator-names"]
    if config is not None:
        header = (Path(__file__).resolve().parents[2] / config.header).resolve()
        flags += [
            f"-DNEO_MAC_GENERATED_CONFIG_HEADER={json.dumps(header.as_posix())}",
            "-DNEO_MAC_USING_GENERATED_CONFIG=1",
            f'-DNEO_MAC_GENERATED_CONFIG_PATH={json.dumps(config.header)}',
        ]
    if config is not None and config.device_header:
        flags += ["-include", config.device_header]
    return flags


def compile_machine_bare(
    plan,
    obj_dir: Path,
    bare_out: Path,
    log_out: Optional[Path] = None,
    reuse_objects: bool = False,
    arch: Optional[str] = None,
    min_macos: Optional[str] = None,
    jobs: int = 1,
    work_dir: Optional[Path] = None,
) -> Dict[str, object]:
    """Compile the bare executable of one machine (TEM-0234).

    The source composition and the definitions of the machine come from the
    plan, which is derived mechanically from ``vc++2017/{machine}.vcxproj``
    and ``src/vm/{machine}``.  Nothing here names a machine.
    """
    obj_dir.mkdir(parents=True, exist_ok=True)
    bare_out.parent.mkdir(parents=True, exist_ok=True)

    target_flags = _target_flags(arch, min_macos)
    env = _target_env(min_macos)

    cxxflags = ["-std=c++17", "-Wall", "-Wextra", "-Werror", *target_flags]
    objcxxflags = cxxflags + ["-fobjc-arc", "-fobjc-exceptions"]
    neo_includes = [
        "-INeoCSCP/include",
        "-INeoCSCP",
        "-INeoCSCP/render",
        "-INeoCSCP/platform/mac",
    ]

    config = plan.config
    core_includes: List[str] = []
    if config is not None and config.include_dir:
        core_includes.append(f"-I{config.include_dir}")
    core_includes += ["-Isrc", f"-I{MAC_COMPAT_INCLUDE}"]

    core_common = [
        "-std=c++17",
        "-Wno-register",
        "-fno-operator-names",
        *target_flags,
        *plan.defines,
        *plan.undefines,
        *core_includes,
        "-include",
        MAC_OSD_PRELUDE,
    ]
    prelude = _config_prelude(plan, Path(__file__).resolve().parents[2], work_dir)
    core_flags = core_common + (["-include", prelude] if prelude else [])
    bridge_extra = [*target_flags, *plan.bridge_defines, *core_includes]
    # TEM-0238: the frontend of a machine sees the generated config of that
    # machine and the device set of that machine.  The device set header is
    # the define adaptation the referencing side (the device catalog) uses,
    # so a device the machine does not have is not referenced at all.
    frontend_flags: List[str] = frontend_compile_flags(plan)


    from .mac_joypad_ports import derive_mac_joypad_ports
    ports, port_evidence, unknown_ports = derive_mac_joypad_ports(
        Path(__file__).resolve().parents[2], plan.core_sources, core_flags,
    )
    frontend_flags += [f"-DNEO_MAC_GUEST_JOYPAD_PORTS={min(ports, 4)}"]
    log_lines: List[str] = [f"# TEM-0257 guest joypads={ports} Mac OSD capacity=4"]
    log_lines.extend("# joypad source " + item for item in port_evidence)
    log_lines.extend(f"# unresolved joypad source {source}: {index}" for source, index in unknown_ports)
    link_objs: List[str] = []
    used_names: Dict[str, int] = {}

    def object_name(prefix: str, source: str) -> Path:
        stem = Path(source).stem
        count = used_names.get(f"{prefix}{stem}", 0)
        used_names[f"{prefix}{stem}"] = count + 1
        suffix = "" if count == 0 else f"_{count}"
        return obj_dir / f"{prefix}{stem}{suffix}.o"

    def compile_one(cmd: List[str], out_obj: Path) -> None:
        if reuse_objects and out_obj.is_file():
            log_lines.append(f"# reuse {out_obj.as_posix()}")
        else:
            _run_checked(cmd + ["-o", str(out_obj)], log_lines, env=env)
        link_objs.append(str(out_obj))

    try:
        if config is not None and config.source:
            compile_one(
                ["clang++", *core_common, "-c", config.source],
                object_name("config_", config.source),
            )

        for source in plan.core_sources:
            # TEM-0347: kuran's CMU800 reads its bundled rhythm samples with
            # create_local_path. Redirect only that translation unit; ROMs
            # and user media keep the core's normal machine-home resolver.
            source_flags = (["-Dcreate_local_path=neo_mac_cmu800_path"]
                            if source == "src/vm/cmu800.cpp" else [])
            compile_one(
                ["clang++", *core_flags, *source_flags, "-c", source],
                object_name("core_", source),
            )

        for source in plan.frontend_sources:
            # The frontend of a machine is compiled in the environment of that
            # machine: its definitions (the machine selector and the device
            # defaults of the core) belong to every frontend file, not only
            # to the ones that reach into the core through the bridge.
            compile_one(
                ["clang++", *cxxflags, *neo_includes, *core_includes, *bridge_extra,
                 *frontend_flags, "-c", source],
                object_name("neo_", source),
            )

        for source in plan.objcxx_sources:
            stem = Path(source).stem
            if stem == "mac_main":
                no_entry_obj = object_name("neo_", source)
                if not (reuse_objects and no_entry_obj.is_file()):
                    _run_checked(
                        [
                            "clang++",
                            *objcxxflags,
                            *neo_includes,
                            "-DNEO_MAC_MAIN_NO_ENTRY",
                            "-c",
                            source,
                            "-o",
                            str(no_entry_obj),
                        ],
                        log_lines,
                        env=env,
                    )
                entry_obj = object_name("neo_entry_", source)
                compile_one(["clang++", *objcxxflags, *neo_includes, "-c", source], entry_obj)
            else:
                compile_one(
                    ["clang++", *objcxxflags, *neo_includes, "-c", source],
                    object_name("neo_", source),
                )

        _run_checked(
            ["clang++", *objcxxflags, *link_objs, *MAC_FRAMEWORKS, "-o", str(bare_out)],
            log_lines,
            env=env,
        )
    finally:
        # The log of a failed compilation is written too: the reason of the
        # failure belongs to the ledger of the run.
        if log_out is not None:
            log_out.parent.mkdir(parents=True, exist_ok=True)
            log_out.write_text("\n".join(log_lines) + "\n", encoding="utf-8")

    return {
        "bare_binary": bare_out.as_posix(),
        "bare_binary_sha256": sha256_file(bare_out),
        "obj_dir": obj_dir.as_posix(),
        "object_count": len(link_objs),
        "arch": arch,
        "min_macos": min_macos,
        "machine": plan.machine,
        "core_source_count": len(plan.core_sources),
        "frontend_source_count": len(plan.frontend_sources),
    }


def compile_x1turbo_bare(
    obj_dir: Path,
    bare_out: Path,
    log_out: Optional[Path] = None,
    reuse_objects: bool = False,
    arch: Optional[str] = None,
    min_macos: Optional[str] = None,
) -> Dict[str, object]:
    """Compile production x1turbo bare executable (no test seams, generated config).

    ``arch``/``min_macos`` select one Universal 2 slice: the slice's own
    ``MACOSX_DEPLOYMENT_TARGET`` is applied to every compile and link step
    (TEM-0169).

    The compilation itself is the machine generic one (TEM-0234): the plan of
    x1turbo is derived from ``vc++2017/x1turbo.vcxproj`` and ``src/vm/x1``,
    and it yields the same source list, the same definitions and the same
    flags as the fixed x1turbo procedure this function used to carry.
    """
    root = Path(__file__).resolve().parents[2]
    plan = mac_machine_plan(root, "x1turbo")
    return compile_machine_bare(
        plan,
        obj_dir=obj_dir,
        bare_out=bare_out,
        log_out=log_out,
        reuse_objects=reuse_objects,
        arch=arch,
        min_macos=min_macos,
        work_dir=obj_dir / "prelude",
    )


def install_bundle_cmu800_assets(machine: str, root: Path, resources_dir: Path) -> Dict[str, object]:
    """Bundle kuran/boyahina rhythm data only for machines compiling CMU800."""
    if "src/vm/cmu800.cpp" not in vcxproj_sources(root, machine):
        return {"bundled": False}
    source = root / "NeoCSCP/assets/cmu800"
    destination = resources_dir / "cmu800"
    destination.mkdir(parents=True, exist_ok=True)
    files = {}
    for name in ("CMU800BassDrum.wav", "CMU800SnareDrum.wav",
                 "CMU800LowTom.wav", "CMU800HighTom.wav", "CMU800Cymbal.wav",
                 "CMU800OpenHiHat.wav", "CMU800ClosedHiHat.wav", "PROVENANCE.md"):
        shutil.copy2(source / name, destination / name)
        files[name] = sha256_file(destination / name)
    return {"bundled": True, "directory": "cmu800", "sha256": files}


def install_bundle_assets(root: Path, resources_dir: Path) -> Dict[str, object]:
    """Copy the build-time assets of the app into the bundle (TEM-0242).

    The bundle is self-contained: the icons of the overlay and the font of
    the menu are copied into ``Contents/Resources``, so the app needs no file
    of the checkout to draw its menu.  The app resolves the icons and the
    font inside its own bundle (``mac_icons_wallpaper.cpp`` and
    ``mac_bundle_resource_path()``).
    """
    root = Path(root)
    resources_dir = Path(resources_dir)
    record: Dict[str, object] = {"icons": [], "font": {}}

    icons_source = root / "persistent" / "icons"
    icons_target = resources_dir / "icons"
    if icons_source.is_dir():
        icons_target.mkdir(parents=True, exist_ok=True)
        for source in sorted(icons_source.iterdir()):
            if not source.is_file() or source.suffix.lower() != ".png":
                continue
            target = icons_target / source.name
            shutil.copy2(source, target)
            record["icons"].append({"path": target.as_posix(),
                                     "sha256": sha256_file(target)})

    font_source = root / "persistent" / "font" / "dotgothic16"
    font_target = resources_dir / "font"
    if font_source.is_dir():
        font_target.mkdir(parents=True, exist_ok=True)
        for name in ("DotGothic16-Regular.ttf", "OFL.txt"):
            source = font_source / name
            if not source.is_file():
                continue
            target = font_target / name
            shutil.copy2(source, target)
            record["font"][name] = {"path": target.as_posix(),
                                    "sha256": sha256_file(target)}
    candidates_source = root / "persistent" / "font" / "candidates"
    candidates_catalog = candidates_source / "catalog.json"
    if candidates_catalog.is_file():
        catalog = json.loads(candidates_catalog.read_text(encoding="utf-8"))
        if catalog["schema"] != "neocscp-mac-font-catalog/1":
            raise ValueError("unsupported Mac font catalog")
        candidates_target = font_target / "candidates"
        candidates_target.mkdir(parents=True, exist_ok=True)
        seen = set()
        record["font_candidates"] = {}
        for candidate in catalog["candidates"]:
            slug = candidate["id"]
            if (not slug or any(c not in "abcdefghijklmnopqrstuvwxyz0123456789-" for c in slug)
                    or slug in seen):
                raise ValueError(f"invalid or duplicate font candidate id: {slug}")
            seen.add(slug)
            is_default = candidate["default"]
            relative = Path("font") if is_default else Path("font") / "candidates" / slug
            files = {}
            for key, digest_key in (("font_path", "sha256"), ("license_path", "license_sha256")):
                bundle_path = Path(candidate[key])
                if (bundle_path.parent != relative or
                        (key == "license_path" and bundle_path.name != "OFL.txt") or
                        (key == "font_path" and bundle_path.suffix.lower() not in (".ttf", ".otf"))):
                    raise ValueError(f"invalid catalog file for {slug}: {bundle_path}")
                target = resources_dir / bundle_path
                if not is_default:
                    source = candidates_source / slug / bundle_path.name
                    if sha256_file(source) != candidate[digest_key]:
                        raise ValueError(f"font asset digest mismatch: {source}")
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(source, target)
                digest = sha256_file(target)
                if digest != candidate[digest_key]:
                    raise ValueError(f"bundled font asset digest mismatch: {target}")
                files[key] = {"path": target.as_posix(), "sha256": digest}
            record["font_candidates"][slug] = files
        eligibility = json.loads((root / "NeoCSCP/platform/mac/font_eligibility.json")
                                 .read_text(encoding="utf-8"))
        if (eligibility["schema"] != "neocscp-mac-font-eligibility/1" or
                eligibility["google_fonts_commit"] != catalog["google_fonts_commit"] or
                set(eligibility["fonts"]) != seen):
            raise ValueError("font eligibility does not match the bundled catalog")
        lines = ["neocscp-mac-font-choices/1"]
        for candidate in catalog["candidates"]:
            sid = candidate["id"]
            measured = eligibility["fonts"][sid]
            locales = measured["locales"]
            columns = (sid, candidate["family"], candidate["font_path"])
            if (measured["sha256"] != candidate["sha256"] or
                    len(set(locales)) != len(locales) or
                    not set(locales) <= {"en", "ja", "zh", "ko", "fr", "es"} or
                    any(not field or any(c in field for c in "\t\r\n") for field in columns)):
                raise ValueError(f"invalid font eligibility for {sid}")
            if locales:
                lines.append("\t".join((*columns, " ".join(locales))))
        choices = candidates_target / "choices.tsv"
        choices.write_text("\n".join(lines) + "\n", encoding="utf-8")
        record["font_choices"] = {"path": choices.as_posix(), "sha256": sha256_file(choices)}
        target_catalog = candidates_target / "catalog.json"
        shutil.copy2(candidates_catalog, target_catalog)
        record["font_catalog"] = {"path": target_catalog.as_posix(),
                                  "sha256": sha256_file(target_catalog)}

    i18n_source = root / "NeoCSCP" / "platform" / "mac" / "i18n"
    i18n_target = resources_dir / "i18n"
    i18n_target.mkdir(parents=True, exist_ok=True)
    record["i18n"] = {}
    for locale in ("en", "ja", "zh", "ko", "fr", "es"):
        name = locale + ".txt"
        target = i18n_target / name
        shutil.copy2(i18n_source / name, target)
        record["i18n"][name] = {"path": target.as_posix(), "sha256": sha256_file(target)}
    return record


def install_bundle_board_assets(
    machine: str, root: Path, resources_dir: Path
) -> Dict[str, object]:
    """Copy a one-board machine's BoardDocument and PNG assets into the bundle (TEM-0308).

    When ``persistent_datas/neo/boards/{machine}.json`` exists, the document and
    every PNG declared in its ``assets`` list are copied into
    ``Contents/Resources`` preserving the repository-relative paths declared in
    the JSON (``persistent_datas/neo/boards/{machine}.json`` and
    ``src/res/{machine}/*.png``).  Each copied PNG is SHA-256 checked against
    the document so the bundle is self-contained and verifiable at runtime by
    ``neo::gui::build_board_view()``.
    """
    root = Path(root)
    resources_dir = Path(resources_dir)
    doc_rel = Path("persistent_datas") / "neo" / "boards" / f"{machine}.json"
    doc_src = root / doc_rel
    if not doc_src.is_file():
        return {"bundled": False}

    doc_data = json.loads(doc_src.read_text(encoding="utf-8"))
    doc_dst = resources_dir / doc_rel
    doc_dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(doc_src, doc_dst)

    copied_assets: List[Dict[str, str]] = []
    for asset in doc_data.get("assets", []):
        rel_path = str(asset.get("path", "")).strip()
        if not rel_path:
            continue
        asset_src = root / rel_path
        if not asset_src.is_file():
            raise FileNotFoundError(
                f"{machine}: missing board asset declared in {doc_rel}: {asset_src}"
            )
        asset_dst = resources_dir / rel_path
        asset_dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(asset_src, asset_dst)
        actual_sha = sha256_file(asset_dst)
        declared_sha = str(asset.get("sha256", "")).lower()
        if declared_sha and actual_sha != declared_sha:
            raise RuntimeError(
                f"{machine}: board asset SHA-256 mismatch for {rel_path}: "
                f"actual={actual_sha} declared={declared_sha}"
            )
        copied_assets.append({
            "key": str(asset.get("key", "")),
            "path": asset_dst.as_posix(),
            "sha256": actual_sha,
        })

    return {
        "bundled": True,
        "document_path": doc_dst.as_posix(),
        "document_sha256": sha256_file(doc_dst),
        "asset_count": len(copied_assets),
        "assets": copied_assets,
    }


def install_bundle_ini(machine: str, root: Path, resources_dir: Path) -> Dict[str, object]:
    """Write the unified ``{machine}.ini`` into the bundle (TEM-0242).

    The ``config/`` folder is abolished: the settings of the emulator, the
    settings of the Mac shell (``[mac]``) and the ``[home]`` record are one
    file.  The bundle carries its own copy (``Contents/Resources/{machine}.ini``)
    so it runs without any file of the checkout; the deployment writes the
    same file next to the bundle, where the launcher reads it from.
    """
    root = Path(root)
    template = root / "NeoCSCP" / "config" / f"{machine}.ini"
    destination = Path(resources_dir) / f"{machine}.ini"
    write_unified_machine_ini(machine, root, destination, template=template)
    return {
        "path": destination.as_posix(),
        "sha256": sha256_file(destination),
        "template": template.as_posix() if template.is_file() else None,
    }


def _default_internal_version(now: Optional[datetime] = None) -> str:
    """Return the build-time internal app version in ``Vyyyymmdd_hhmmss`` local time."""
    stamp = now if now is not None else datetime.now()
    return stamp.strftime("V%Y%m%d_%H%M%S")


def package_mac_app(
    machine: str,
    binary: Path,
    out_dir: Path,
    rc_dir: Path = Path("src/res"),
    app_name: Optional[str] = None,
    executable_name: Optional[str] = None,
    bundle_id: Optional[str] = None,
    display_name: Optional[str] = None,
    icns_file: Optional[Path] = None,
    version: Optional[str] = None,
    build_version: Optional[str] = None,
    png_out: Optional[Path] = None,
    manifest_out: Optional[Path] = None,
    launcher_binary: Optional[Path] = None,
) -> Dict[str, object]:
    """Create a macOS .app bundle from an existing bare executable and {machine}.rc icon.

    ``launcher_binary`` installs the resident-app launcher (compiled from
    ``tools/neocscp/neocscp_launcher.c``) as the bundle's main executable and keeps
    the app binary next to it as ``{exec_name}-real``: LaunchServices refuses to
    start a bundle whose main executable is not a Mach-O, and the launcher is
    what passes ``--machine`` / ``--config`` / ``--home-ini`` to the app.
    """
    if not binary.is_file():
        raise FileNotFoundError(f"bare executable not found: {binary}")

    default_version = (
        _default_internal_version()
        if (version is None or build_version is None)
        else None
    )
    resolved_version = version if version is not None else default_version
    resolved_build_version = (
        build_version if build_version is not None else default_version
    )

    app_base = app_name or machine
    exec_name = executable_name or machine
    bid = bundle_id or f"jp.neocscp.mac.{machine}"
    root = Path(__file__).resolve().parents[2]
    device_name = display_name or resolve_device_name(machine, root)
    icon_target = _resolve_icon_target(machine, root, rc_dir)

    # 1. Mechanically resolve IDI_ICON1 in src/res/{machine}.rc -> .ico.
    rc_ref = resolve_icon_from_rc(icon_target, rc_dir=rc_dir)
    icon_stem = rc_ref.ico_path.stem

    # 2. Construct fresh .app bundle directory layout without disturbing bare binary.
    bundle_dir = out_dir / f"{app_base}.app"
    # Guard (boss approved 2026-11-30): never let packaging recreate the
    # standing app. With --out-dir <checkout>/NeoCSCP the rmtree below would
    # delete the deployed bundle (measured in TEM-0139). Abort first.
    standing_app = (root / "NeoCSCP" / bundle_dir.name).resolve()
    if bundle_dir.resolve() == standing_app:
        raise SystemExit(f"ABORT: package target is the standing app: {bundle_dir}")
    contents_dir = bundle_dir / "Contents"
    macos_dir = contents_dir / "MacOS"
    resources_dir = contents_dir / "Resources"

    if bundle_dir.exists():
        shutil.rmtree(bundle_dir)
    macos_dir.mkdir(parents=True, exist_ok=True)
    resources_dir.mkdir(parents=True, exist_ok=True)

    # 3. Copy bare executable into Contents/MacOS/{exec_name} (keep bare binary intact).
    #    With a launcher, the launcher becomes the bundle's main executable
    #    (LaunchServices needs a Mach-O there) and the app binary is installed
    #    next to it as {exec_name}-real, which is what the launcher execs.
    bundle_exec = macos_dir / exec_name
    app_exec = bundle_exec
    if launcher_binary is not None:
        if not launcher_binary.is_file():
            raise FileNotFoundError(f"launcher binary not found: {launcher_binary}")
        app_exec = macos_dir / f"{exec_name}-real"
        shutil.copy2(binary, app_exec)
        mode = app_exec.stat().st_mode
        app_exec.chmod(mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        shutil.copy2(launcher_binary, bundle_exec)
    else:
        shutil.copy2(binary, bundle_exec)
    mode = bundle_exec.stat().st_mode
    bundle_exec.chmod(mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    # 4. Generate and pixel-verify .icns in Contents/Resources/{icon_stem}.icns.
    icns_path = resources_dir / f"{icon_stem}.icns"
    if icns_file is not None:
        # Used only where iconutil cannot run (for example a restricted CI
        # sandbox).  The caller must name an already verified ICNS; this path
        # never alters the source artwork or reuses a resident executable.
        icns_file = Path(icns_file)
        if not icns_file.is_file():
            raise FileNotFoundError(f"ICNS fallback not found: {icns_file}")
        shutil.copy2(icns_file, icns_path)
        icon_record = {"reused_icns": icns_file.as_posix(), "sha256": sha256_file(icns_path)}
    else:
        icon_record = convert_machine_icon(
            machine=icon_target,
            icns_out=icns_path,
            rc_dir=rc_dir,
            png_out=png_out,
            manifest_out=None,
        )

    # 4.5. TEM-0240: the home-assets tool is not bundled any more.  The
    # compatible ROM/FONT download is not public, so the distributed
    # app must not carry a download means.  The tool stays in the tree
    # (tools/neocscp/home_assets) and the copy is kept here, disabled.
    # assets_tool = root / "tools" / "neocscp" / "home_assets" / "neocscp_home_assets.py"
    # if assets_tool.is_file():
    #     shutil.copy2(assets_tool, resources_dir / "neocscp_home_assets.py")

    # 4.6. TEM-0242: the bundle is self-contained.  Everything the app needs
    # that is decided at build time goes inside the bundle: the icons of the
    # overlay, the font of the menu and the unified {machine}.ini (the
    # settings of the emulator and the [home] record in one file).  The only
    # file that may live outside the bundle is the {machine}.ini next to it
    # (the deployment writes it there) and the media files of the home.
    asset_record = install_bundle_assets(root, resources_dir)
    cmu800_record = install_bundle_cmu800_assets(machine, root, resources_dir)
    board_asset_record = install_bundle_board_assets(machine, root, resources_dir)
    ini_record = install_bundle_ini(machine, root, resources_dir)

    # 5. Write Contents/Info.plist with CFBundleIconFile pointing to {icon_stem}.
    info_plist_data = {
        "CFBundleDevelopmentRegion": "en",
        "CFBundleDisplayName": device_name,
        "CFBundleExecutable": exec_name,
        "CFBundleIconFile": icon_stem,
        "CFBundleIdentifier": bid,
        "CFBundleInfoDictionaryVersion": "6.0",
        "CFBundleName": device_name,
        "CFBundlePackageType": "APPL",
        "CFBundleShortVersionString": resolved_version,
        "CFBundleVersion": resolved_build_version,
        "NSHighResolutionCapable": True,
        "NSHumanReadableCopyright": "© Takeda.Toshiya and contributors — Common Source Code Project",
        "NSPrincipalClass": "NSApplication",
    }
    info_plist_path = contents_dir / "Info.plist"
    with info_plist_path.open("wb") as fp:
        plistlib.dump(info_plist_data, fp, fmt=plistlib.FMT_XML, sort_keys=True)

    # 6. Write Contents/PkgInfo.
    pkginfo_path = contents_dir / "PkgInfo"
    pkginfo_path.write_bytes(b"APPL????")

    # 7. Lint Info.plist with macOS plutil when available.
    plutil_status = "skipped"
    if shutil.which("plutil"):
        proc = subprocess.run(
            ["plutil", "-lint", str(info_plist_path)],
            capture_output=True,
            text=True,
        )
        if proc.returncode != 0:
            raise RuntimeError(
                f"plutil -lint failed for {info_plist_path}: {proc.stdout} {proc.stderr}"
            )
        plutil_status = proc.stdout.strip() or "OK"

    bare_sha = sha256_file(binary)
    bundle_exec_sha = sha256_file(bundle_exec)
    app_exec_sha = sha256_file(app_exec)
    if launcher_binary is None and bare_sha != bundle_exec_sha:
        raise RuntimeError("bundle executable SHA-256 differs from bare executable")

    manifest: Dict[str, object] = {
        "schema": "neocscp-mac-app-bundle/1",
        "machine": machine,
        "bare_binary": {
            "path": binary.as_posix(),
            "exists": binary.is_file(),
            "sha256": bare_sha,
        },
        "bundle": {
            "path": bundle_dir.as_posix(),
            "executable_path": bundle_exec.as_posix(),
            "executable_sha256": bundle_exec_sha,
            "app_executable_path": app_exec.as_posix(),
            "app_executable_sha256": app_exec_sha,
            "launcher_binary": launcher_binary.as_posix() if launcher_binary else None,
            "info_plist_path": info_plist_path.as_posix(),
            "info_plist_sha256": sha256_file(info_plist_path),
            "pkginfo_path": pkginfo_path.as_posix(),
            "icns_path": icns_path.as_posix(),
            "icns_sha256": sha256_file(icns_path),
            "CFBundleExecutable": exec_name,
            "CFBundleIconFile": icon_stem,
            "CFBundleIdentifier": bid,
            "CFBundleDisplayName": device_name,
            "CFBundleName": device_name,
            "plutil_lint": plutil_status,
        },
        "icon": icon_record,
        "assets": asset_record,
        "cmu800_assets": cmu800_record,
        "board_assets": board_asset_record,
        "ini": ini_record,
    }

    if manifest_out is not None:
        manifest_out.parent.mkdir(parents=True, exist_ok=True)
        manifest_out.write_text(
            json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )
    return manifest


def _lipo_info(path: Path) -> Dict[str, object]:
    """Return the fat-header arch list of a Mach-O file."""
    proc = subprocess.run(
        ["lipo", "-info", str(path)], capture_output=True, text=True
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"lipo -info failed for {path}: {proc.stdout.strip()} {proc.stderr.strip()}"
        )
    text = proc.stdout.strip()
    archs: List[str] = []
    if "Architectures in the fat file" in text:
        archs = text.split("are:")[-1].split()
    elif "Non-fat file" in text:
        archs = [text.split("is architecture:")[-1].strip()]
    return {"output": text, "architectures": archs}


def _otool_min_versions(path: Path, archs: Sequence[str]) -> Dict[str, Dict[str, object]]:
    """Read the minimum OS of every slice of a (fat) Mach-O via otool.

    LC_BUILD_VERSION carries ``minos``; older toolchains emit
    LC_VERSION_MIN_MACOSX with ``version`` instead.
    """
    result: Dict[str, Dict[str, object]] = {}
    for arch in archs:
        proc = subprocess.run(
            ["otool", "-arch", arch, "-l", str(path)],
            capture_output=True,
            text=True,
        )
        if proc.returncode != 0:
            raise RuntimeError(
                f"otool -arch {arch} -l failed for {path}: "
                f"{proc.stdout.strip()} {proc.stderr.strip()}"
            )
        entry: Dict[str, object] = {"load_command": None, "min_version": None, "sdk": None}
        lines = proc.stdout.splitlines()
        for index, line in enumerate(lines):
            if "LC_BUILD_VERSION" in line:
                entry["load_command"] = "LC_BUILD_VERSION"
                for follow in lines[index + 1 : index + 6]:
                    stripped = follow.strip()
                    if stripped.startswith("minos "):
                        entry["min_version"] = stripped.split()[1]
                    elif stripped.startswith("sdk "):
                        entry["sdk"] = stripped.split()[1]
                break
            if "LC_VERSION_MIN_MACOSX" in line:
                entry["load_command"] = "LC_VERSION_MIN_MACOSX"
                for follow in lines[index + 1 : index + 4]:
                    stripped = follow.strip()
                    if stripped.startswith("version "):
                        entry["min_version"] = stripped.split()[1]
                break
        result[arch] = entry
    return result


def verify_universal2_binary(
    path: Path,
    expected: Sequence[tuple] = UNIVERSAL2_SLICES,
    work_dir: Optional[Path] = None,
) -> Dict[str, object]:
    """Mechanically verify that a Mach-O is a fat binary with the expected slices.

    Checks (TEM-0169):
      1. ``lipo -info`` reports a fat file carrying every expected architecture;
      2. per slice, ``otool`` reports the expected minimum macOS version
         (LC_BUILD_VERSION ``minos`` or LC_VERSION_MIN_MACOSX ``version``).
    """
    if not path.is_file():
        raise FileNotFoundError(f"binary not found: {path}")
    info = _lipo_info(path)
    archs: List[str] = list(info["architectures"])
    expected_archs = [arch for arch, _ in expected]
    missing = [arch for arch in expected_archs if arch not in archs]
    if missing:
        raise RuntimeError(
            f"{path}: not a Universal 2 binary, missing architectures {missing} "
            f"(lipo -info: {info['output']})"
        )
    if len(archs) < 2:
        raise RuntimeError(f"{path}: expected a fat binary, got {info['output']}")
    min_versions = _otool_min_versions(path, expected_archs)
    mismatches: List[str] = []
    slices: Dict[str, Dict[str, object]] = {}
    for arch, expected_min in expected:
        entry = min_versions[arch]
        slices[arch] = {
            "expected_min_macos": expected_min,
            "observed_min_macos": entry["min_version"],
            "load_command": entry["load_command"],
            "sdk": entry["sdk"],
        }
        observed = entry["min_version"]
        if observed is None:
            mismatches.append(f"{arch}: no minimum OS version found")
        elif _version_key(str(observed)) != _version_key(expected_min):
            mismatches.append(f"{arch}: min OS {observed} != expected {expected_min}")
    if mismatches:
        raise RuntimeError(f"{path}: slice verification failed: {mismatches}")
    return {
        "binary": path.as_posix(),
        "sha256": sha256_file(path),
        "fat": True,
        "lipo_info": info["output"],
        "architectures": archs,
        "slices": slices,
        "verified": True,
    }


def _version_key(version: str) -> tuple:
    parts = []
    for chunk in version.split("."):
        try:
            parts.append(int(chunk))
        except ValueError:
            parts.append(0)
    while len(parts) < 2:
        parts.append(0)
    return tuple(parts)


class CodesignError(RuntimeError):
    """A signing failure whose diagnostics must never be summarized."""

    def __init__(self, description: str, proc: subprocess.CompletedProcess):
        self.stderr = proc.stderr
        self.stdout = proc.stdout
        super().__init__(
            description + "\n" + proc.stdout.decode("utf-8", errors="surrogateescape")
            + proc.stderr.decode("utf-8", errors="surrogateescape")
        )


def _check_codesign(proc: subprocess.CompletedProcess, description: str,
                    log_path: Optional[Path]) -> None:
    if proc.returncode == 0:
        return
    # Keep bytes intact, including blank lines, CRLF and trailing whitespace.
    if log_path is not None:
        log_path = Path(log_path)
        log_path.parent.mkdir(parents=True, exist_ok=True)
        with log_path.open("ab") as fp:
            fp.write(proc.stderr)
    if hasattr(sys.stderr, "buffer"):
        sys.stderr.buffer.write(proc.stderr)
        sys.stderr.buffer.flush()
    else:
        sys.stderr.write(proc.stderr.decode("utf-8", errors="surrogateescape"))
        sys.stderr.flush()
    raise CodesignError(description, proc)


def codesign_app_bundle(
    bundle_dir: Path,
    identity: Optional[str] = None,
    entitlements: Optional[Path] = None,
    fallback_to_adhoc: bool = False,
    log_path: Optional[Path] = None,
) -> Dict[str, object]:
    """Sign a .app bundle (ad-hoc by default) and report the resulting signature.

    Ad-hoc signing (``-s -``) keeps the bundle runnable on the build machine
    without a Developer ID; the standing app was already ad-hoc signed.
    Nested Mach-O files (the app binary next to the launcher) are signed first
    so the bundle seal records their code directory.

    TEM-0283: ``identity`` is the certificate to sign with.  With
    ``fallback_to_adhoc`` the bundle is signed ad-hoc when the signing with
    the certificate fails (a locked keychain, a refused key); the record
    says so.  The fallback is used for the DEFAULT certificate only: an
    identity the caller asked for explicitly must not be silently replaced.

    Failed codesign stderr is appended verbatim to ``log_path`` (default:
    the bundle parent's ``logs/codesign.log``) and emitted to stderr.
    Successful signing keeps the existing result and produces no failure log.
    """
    if not bundle_dir.is_dir():
        raise FileNotFoundError(f"bundle not found: {bundle_dir}")
    if log_path is None:
        log_path = bundle_dir.parent / "logs" / "codesign.log"
    sign_id = identity or "-"
    if sign_id != "-":
        from .signing_identity import unlock_signing_keychain

        unlock = unlock_signing_keychain()
        if unlock.get("attempted") and not unlock.get("unlocked"):
            record = _codesign_app_bundle(bundle_dir, "-", entitlements, log_path)
            record["identity_fallback"] = {
                "requested_identity": sign_id,
                "note": (
                    f"failed to unlock the signing keychain for {sign_id}; "
                    f"the bundle is signed ad-hoc instead"
                ),
            }
            return record
    try:
        return _codesign_app_bundle(bundle_dir, sign_id, entitlements, log_path)
    except RuntimeError as exc:
        if not fallback_to_adhoc or sign_id == "-":
            raise
        record = _codesign_app_bundle(bundle_dir, "-", entitlements, log_path)
        record["identity_fallback"] = {
            "requested_identity": sign_id,
            "note": (
                f"the signing with {sign_id} failed; the bundle is signed "
                f"ad-hoc instead\n{exc}"
            ),
        }
        return record


def _codesign_app_bundle(
    bundle_dir: Path,
    sign_id: str,
    entitlements: Optional[Path] = None,
    log_path: Optional[Path] = None,
) -> Dict[str, object]:
    """Sign the bundle with ``sign_id`` (``-`` is the ad-hoc signature)."""
    bundle_dir = Path(bundle_dir)
    contents_dir = bundle_dir / "Contents"
    macos_dir = contents_dir / "MacOS"
    main_executable = ""
    info_plist_path = contents_dir / "Info.plist"
    if info_plist_path.is_file():
        with info_plist_path.open("rb") as fp:
            main_executable = str(plistlib.load(fp).get("CFBundleExecutable", ""))
    nested_signed: List[str] = []
    if macos_dir.is_dir():
        for candidate in sorted(macos_dir.iterdir()):
            if not candidate.is_file() or candidate.name == main_executable:
                continue
            if candidate.read_bytes()[:4] not in (
                b"\xcf\xfa\xed\xfe",
                b"\xce\xfa\xed\xfe",
                b"\xca\xfe\xba\xbe",
            ):
                continue
            nested = subprocess.run(
                ["codesign", "--force", "--sign", sign_id, "--timestamp=none", str(candidate)],
                capture_output=True,
            )
            _check_codesign(nested, f"codesign failed for {candidate}:", log_path)
            nested_signed.append(candidate.name)
    sign_args = ["codesign", "--force", "--sign", sign_id]
    if entitlements is not None:
        sign_args += ["--entitlements", str(entitlements)]
    sign_args += ["--timestamp=none", str(bundle_dir)]
    proc = subprocess.run(sign_args, capture_output=True)
    _check_codesign(proc, f"codesign failed for {bundle_dir}:", log_path)
    verify = subprocess.run(
        ["codesign", "--verify", "--deep", "--strict", str(bundle_dir)],
        capture_output=True,
    )
    _check_codesign(verify, f"codesign --verify failed for {bundle_dir}:", log_path)
    detail = subprocess.run(
        ["codesign", "-dv", "--verbose=2", str(bundle_dir)],
        capture_output=True,
        text=True,
    )
    return {
        "bundle": bundle_dir.as_posix(),
        "identity": sign_id,
        "nested_signed": nested_signed,
        "verified": True,
        "detail": detail.stderr.strip(),
    }


def build_machine_app(
    machine: str,
    out_dir: Path,
    obj_dir: Optional[Path] = None,
    rc_dir: Path = Path("src/res"),
    app_name: Optional[str] = None,
    executable_name: Optional[str] = None,
    bundle_id: Optional[str] = None,
    display_name: Optional[str] = None,
    icns_file: Optional[Path] = None,
    log_dir: Optional[Path] = None,
    manifest_out: Optional[Path] = None,
    png_out: Optional[Path] = None,
    launcher_source: Optional[Path] = None,
    sign: bool = True,
    identity: Optional[str] = None,
    fallback_to_adhoc: bool = False,
    reuse_objects: bool = False,
    slices: Sequence[tuple] = UNIVERSAL2_SLICES,
) -> Dict[str, object]:
    """Build the .app bundle of one machine as Universal 2 (TEM-0234).

    The source composition and the definitions of the machine are derived
    mechanically; the packaging steps (lipo, bundle, signature, slice
    verification) are the ones of the x1turbo procedure.

    TEM-0283: ``identity`` is the code signing identity of the bundle; it
    is None for the ad-hoc signature (``codesign -s -``).
    """
    root = Path(__file__).resolve().parents[2]
    out_dir = Path(out_dir)
    obj_dir = Path(obj_dir) if obj_dir is not None else (out_dir / "obj")
    log_dir = Path(log_dir) if log_dir is not None else (out_dir / "logs")
    out_dir.mkdir(parents=True, exist_ok=True)
    log_dir.mkdir(parents=True, exist_ok=True)

    plan = mac_machine_plan(root, machine)
    app_base = app_name or machine
    exec_name = executable_name or machine

    slice_records: List[Dict[str, object]] = []
    slice_binaries: List[Path] = []
    for arch, min_macos in slices:
        slice_out = out_dir / "slices" / f"{exec_name}-{arch}"
        info = compile_machine_bare(
            plan,
            obj_dir=obj_dir / arch,
            bare_out=slice_out,
            log_out=log_dir / f"compile-{arch}.log",
            reuse_objects=reuse_objects,
            arch=arch,
            min_macos=min_macos,
            work_dir=obj_dir / arch / "prelude",
        )
        slice_binaries.append(slice_out)
        slice_records.append({
            "arch": arch,
            "min_macos": min_macos,
            "path": slice_out.as_posix(),
            "sha256": info["bare_binary_sha256"],
        })

    fat_binary = out_dir / "bin" / exec_name
    fat_binary.parent.mkdir(parents=True, exist_ok=True)
    _run_checked([
        "lipo",
        "-create",
        *[str(path) for path in slice_binaries],
        "-output",
        str(fat_binary),
    ])
    fat_info = _lipo_info(fat_binary)

    launcher_binary: Optional[Path] = None
    launcher_slices: List[Dict[str, object]] = []
    if launcher_source is not None:
        launcher_source = Path(launcher_source)
        if not launcher_source.is_file():
            raise FileNotFoundError(f"launcher source not found: {launcher_source}")
        launcher_slice_bins: List[Path] = []
        for arch, min_macos in slices:
            slice_out = out_dir / "slices" / f"launcher-{arch}"
            slice_out.parent.mkdir(parents=True, exist_ok=True)
            _run_checked([
                "clang",
                "-O2",
                "-arch",
                arch,
                f"-mmacosx-version-min={min_macos}",
                str(launcher_source),
                "-o",
                str(slice_out),
            ])
            launcher_slice_bins.append(slice_out)
            launcher_slices.append({
                "arch": arch,
                "min_macos": min_macos,
                "path": slice_out.as_posix(),
            })
        launcher_binary = out_dir / "bin" / f"{exec_name}-launcher"
        launcher_binary.parent.mkdir(parents=True, exist_ok=True)
        _run_checked([
            "lipo",
            "-create",
            *[str(path) for path in launcher_slice_bins],
            "-output",
            str(launcher_binary),
        ])

    bundle_dir = out_dir / f"{app_base}.app"
    if bundle_dir.exists():
        raise RuntimeError(
            f"ABORT: the bundle directory already exists and is never deleted here: {bundle_dir}")

    manifest = package_mac_app(
        machine=machine,
        binary=fat_binary,
        out_dir=out_dir,
        rc_dir=rc_dir,
        app_name=app_base,
        executable_name=exec_name,
        bundle_id=bundle_id or f"jp.neocscp.mac.{machine}",
        display_name=display_name,
        icns_file=icns_file,
        png_out=Path(png_out) if png_out else None,
        manifest_out=None,
        launcher_binary=launcher_binary,
    )

    sign_record: Optional[Dict[str, object]] = None
    if sign:
        sign_record = codesign_app_bundle(bundle_dir, identity=identity,
                                          fallback_to_adhoc=fallback_to_adhoc,
                                          log_path=log_dir / "codesign.log")

    bundle_exec = bundle_dir / "Contents" / "MacOS" / exec_name
    app_exec = bundle_dir / "Contents" / "MacOS" / f"{exec_name}-real"
    verification = verify_universal2_binary(app_exec, slices)
    launcher_verification: Optional[Dict[str, object]] = None
    if launcher_binary is not None:
        launcher_verification = verify_universal2_binary(launcher_binary, slices)

    record: Dict[str, object] = {
        "schema": "neocscp-mac-universal2/1",
        "machine": machine,
        "plan": plan.as_dict(),
        "slices": slice_records,
        "fat_binary": {
            "path": fat_binary.as_posix(),
            "sha256": sha256_file(fat_binary),
            "lipo_info": fat_info["output"],
            "architectures": fat_info["architectures"],
        },
        "bundle": manifest["bundle"],
        "codesign": sign_record,
        "verification": verification,
        "launcher_slices": launcher_slices,
        "launcher_verification": launcher_verification,
    }
    if manifest_out is not None:
        manifest_out = Path(manifest_out)
        manifest_out.parent.mkdir(parents=True, exist_ok=True)
        manifest_out.write_text(
            json.dumps(record, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )
    return record


def build_x1turbo_universal2(
    out_dir: Path,
    obj_dir: Optional[Path] = None,
    rc_dir: Path = Path("src/res"),
    app_name: str = "x1turbo",
    executable_name: str = "x1turbo",
    bundle_id: str = "jp.neocscp.mac.x1turbo",
    display_name: Optional[str] = None,
    icns_file: Optional[Path] = None,
    log_dir: Optional[Path] = None,
    manifest_out: Optional[Path] = None,
    png_out: Optional[Path] = None,
    launcher_source: Optional[Path] = None,
    sign: bool = True,
    identity: Optional[str] = None,
    reuse_objects: bool = False,
) -> Dict[str, object]:
    """Build the x1turbo app as Universal 2 and verify every slice.

    Steps (TEM-0169):
      1. compile+link each slice on its own (x86_64 -> min macOS 10.15,
         arm64 -> min macOS 11.0);
      2. ``lipo -create`` the two slice binaries into one fat executable;
      3. package the .app bundle;
      4. sign it;
      5. mechanically verify the fat header and the per-slice minimum OS.

    The machine generic builder (TEM-0234) carries the steps; the plan of
    x1turbo is derived from ``vc++2017/x1turbo.vcxproj`` and ``src/vm/x1``
    and yields the source list, the definitions and the flags of the fixed
    x1turbo procedure.
    """
    return build_machine_app(
        "x1turbo",
        out_dir=Path(out_dir),
        obj_dir=Path(obj_dir) if obj_dir is not None else None,
        rc_dir=rc_dir,
        app_name=app_name,
        executable_name=executable_name,
        bundle_id=bundle_id,
        display_name=display_name,
        icns_file=icns_file,
        log_dir=Path(log_dir) if log_dir is not None else None,
        manifest_out=Path(manifest_out) if manifest_out is not None else None,
        png_out=Path(png_out) if png_out else None,
        launcher_source=Path(launcher_source) if launcher_source is not None else None,
        sign=sign,
        identity=identity,
        reuse_objects=reuse_objects,
    )


L89_DEPLOYMENT_ROOT = Path.home() / "Documents" / "Legacy89DiskKit" / "x1turboROM"


def _write_if_empty(path: Path, data: str) -> bool:
    """Write a text bootstrap file only when it does not contain user data."""
    if path.is_file() and path.stat().st_size > 0:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(data, encoding="utf-8")
    return True


def _read_l89_home_folder(path: Path) -> Optional[str]:
    """Return a usable ``[home] folder`` value, or None for a broken ini."""
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return None
    in_home = False
    for raw in lines:
        line = raw.strip()
        if not line or line.startswith((";", "#")):
            continue
        if line.startswith("["):
            in_home = line == "[home]"
            continue
        if not in_home or "=" not in line:
            continue
        key, value = (part.strip() for part in line.split("=", 1))
        if key == "folder" and value:
            return value
    return None


def _write_l89_home_ini(path: Path, destination: Path) -> None:
    """Write the two-line home ini with physical LF bytes, never escaped text."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(f"[home]\nfolder = {destination}\n", encoding="utf-8")


def _set_ini_home_folder(path: Path, home: str) -> None:
    """Set the ``folder`` key of the ``[home]`` section of an ini file.

    The other sections of the file are kept (the ini of the machine is one
    file: the settings of the emulator, the settings of the shell and the
    home record, TEM-0242).
    """
    path = Path(path)
    lines = path.read_text(encoding="utf-8").splitlines()
    result: List[str] = []
    in_home = False
    written = False
    for line in lines:
        text = line.strip()
        if text.startswith("[") and text.endswith("]"):
            if in_home and not written:
                result.append(f"folder = {home}")
                written = True
            in_home = text == "[home]"
            result.append(line)
            continue
        if in_home and not written and "=" in text:
            key = text.split("=", 1)[0].strip()
            if key == "folder":
                result.append(f"folder = {home}")
                written = True
                continue
        result.append(line)
    if not written:
        if in_home:
            result.append(f"folder = {home}")
        else:
            if result and result[-1].strip():
                result.append("")
            result.append("[home]")
            result.append(f"folder = {home}")
    path.write_text("\n".join(result).rstrip("\n") + "\n", encoding="utf-8")


def install_l89_bundle(bundle_dir: Path, destination: Path = L89_DEPLOYMENT_ROOT) -> Dict[str, object]:
    """Install the isolated L89 bundle and bootstrap only missing home assets.

    This deliberately accepts only the boss-designated Legacy89 location: it
    prevents an accidental deployment into the resident checkout or CSCPM.
    Existing non-empty files are left untouched, except for an unparsable
    home-selection ini from an earlier broken installer. The app replacement
    itself is atomic.
    """
    bundle_dir = Path(bundle_dir)
    destination = Path(destination).expanduser()
    if destination != L89_DEPLOYMENT_ROOT:
        raise SystemExit(f"ABORT: L89 deployment must be exactly {L89_DEPLOYMENT_ROOT}")
    if not bundle_dir.is_dir():
        raise FileNotFoundError(f"bundle not found: {bundle_dir}")
    source_binary = bundle_dir / "Contents" / "MacOS" / "x1turbo-real"
    if not source_binary.is_file():
        raise FileNotFoundError(f"L89 bundle lacks launcher payload: {source_binary}")

    destination.mkdir(parents=True, exist_ok=True)
    # TEM-0242: the config/ folder is abolished.  The one ini of the machine
    # lives next to the bundle ({destination}/x1turbo.ini).
    for name in ("CommonSourceCodeProject", "DISK", "CART", "TAPE", "CD", "logs"):
        (destination / name).mkdir(exist_ok=True)
    home_ini = destination / "x1turbo.ini"
    home_ini_created = not home_ini.is_file() or home_ini.stat().st_size == 0
    home_ini_repaired = False
    bundle_ini = bundle_dir / "Contents" / "Resources" / "x1turbo.ini"
    if home_ini_created:
        # The unified ini of the bundle, with the home of this deployment.
        if bundle_ini.is_file():
            shutil.copy2(bundle_ini, home_ini)
            _set_ini_home_folder(home_ini, str(destination))
        else:
            _write_l89_home_ini(home_ini, destination)
    else:
        recorded = _read_l89_home_folder(home_ini)
        if recorded is None:
            # The former installer wrote literal backslash-n characters. Such
            # a file is not a valid [home] selection and is safe to repair.
            _write_l89_home_ini(home_ini, destination)
            home_ini_repaired = True
            recorded = str(destination)
        if recorded != str(destination):
            raise RuntimeError(
                f"refusing to replace existing non-empty {home_ini}; [home] folder is {recorded!r}"
            )

    # TEM-0240: the asset provisioner is disabled: the first release is
    # the app only, without the compatible ROM download and without the
    # font generation.  The user puts the ROM/FONT files they dumped
    # from the machine they own into the home folder.  The call is kept
    # here, disabled, so it can come back with the licence question
    # settled.
    # The asset provisioner has its own size>0 guard for every ROM/disk file.
    # assets_tool = root / "tools" / "neocscp" / "home_assets" / "neocscp_home_assets.py"
    # assets = subprocess.run(
    #     [sys.executable, str(assets_tool), "--target-dir", str(destination)],
    #     capture_output=True, text=True,
    # )
    assets = None

    installed_app = destination / "x1turbo.app"
    stage = destination / ".x1turbo.app.install-stage"
    backup = destination / ".x1turbo.app.install-backup"
    for path in (stage, backup):
        if path.exists():
            shutil.rmtree(path)
    shutil.copytree(bundle_dir, stage, symlinks=True)
    if installed_app.exists():
        installed_app.rename(backup)
    try:
        stage.rename(installed_app)
    except Exception:
        if backup.exists():
            backup.rename(installed_app)
        raise
    if backup.exists():
        shutil.rmtree(backup)

    binary = installed_app / "Contents" / "MacOS" / "x1turbo-real"
    root = Path(__file__).resolve().parents[2]
    commit = subprocess.run(
        ["git", "-C", str(root), "rev-parse", "HEAD"], capture_output=True, text=True, check=True
    ).stdout.strip()
    manifest = {
        "schema": "neocscp-l89-build-manifest/1",
        "commit": commit,
        "build_utc": datetime.now(timezone.utc).isoformat(),
        "bundle_id": "jp.neocscp.mac.x1turbo-l89",
        "display_name": "SHARP X1turbo L89",
        "app": str(installed_app),
        "binary": str(binary),
        "binary_sha256": sha256_file(binary),
        "home_ini": str(home_ini),
        "home_ini_created": home_ini_created,
        "home_ini_repaired": home_ini_repaired,
        "asset_provision_exit": assets.returncode if assets is not None else None,
        "asset_provision_stdout": assets.stdout if assets is not None else "",
        "asset_provision_stderr": assets.stderr if assets is not None else "",
    }
    manifest_path = destination / "build-manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\\n", encoding="utf-8")
    return manifest


def deploy_app_bundle(
    bundle_dir: Path,
    dest_app: Path,
    executable_name: str = "x1turbo",
) -> Dict[str, object]:
    """Install a verified .app bundle as the standing (resident) application.

    The bundle is built elsewhere (a scratch out-dir) and only installed here,
    so the standing app is never the target of a package run: the historical
    accident (TEM-0139) was packaging straight into ``<checkout>/NeoCSCP``,
    where the bundle is rebuilt in place and a failure leaves nothing behind.

    The destination must live inside the checkout (the standing app is
    ``<checkout>/NeoCSCP/x1turbo.app``; ``/Applications/NeoCSCP/SHARP
    X1turbo.app`` is a symlink to it), so this never writes outside it.
    """
    bundle_dir = Path(bundle_dir)
    dest_app = Path(dest_app)
    root = Path(__file__).resolve().parents[2]
    if not bundle_dir.is_dir():
        raise FileNotFoundError(f"bundle not found: {bundle_dir}")
    dest_resolved = dest_app.resolve()
    try:
        dest_resolved.relative_to(root.resolve())
    except ValueError:
        raise SystemExit(
            f"ABORT: deployment target must live inside the checkout: {dest_app}"
        )

    app_exec = bundle_dir / "Contents" / "MacOS" / f"{executable_name}-real"
    launcher_exec = bundle_dir / "Contents" / "MacOS" / executable_name
    verification = verify_universal2_binary(app_exec, UNIVERSAL2_SLICES)
    launcher_verification = verify_universal2_binary(launcher_exec, UNIVERSAL2_SLICES)
    codesign_app_bundle(bundle_dir)

    dest_app.parent.mkdir(parents=True, exist_ok=True)
    stage = dest_app.parent / f".{dest_app.name}.deploy-stage"
    backup = dest_app.parent / f".{dest_app.name}.deploy-backup"
    for path in (stage, backup):
        if path.exists():
            shutil.rmtree(path)
    shutil.copytree(bundle_dir, stage, symlinks=True)
    replaced = False
    try:
        if dest_app.exists():
            dest_app.rename(backup)
        stage.rename(dest_app)
        replaced = True
    finally:
        if not replaced and backup.exists():
            backup.rename(dest_app)
        if stage.exists():
            shutil.rmtree(stage)
    if backup.exists():
        shutil.rmtree(backup)

    installed_app = dest_app / "Contents" / "MacOS" / f"{executable_name}-real"
    installed_launcher = dest_app / "Contents" / "MacOS" / executable_name

    # TEM-0242: the one ini of the machine lives next to the bundle.  The
    # resident deployment writes it there when it is missing; an ini that is
    # already there is the state of the user and is never replaced.
    neighbour_ini = dest_app.parent / f"{executable_name}.ini"
    bundle_ini = dest_app / "Contents" / "Resources" / f"{executable_name}.ini"
    ini_created = False
    if not neighbour_ini.is_file() and bundle_ini.is_file():
        shutil.copy2(bundle_ini, neighbour_ini)
        ini_created = True
    installed_verification = verify_universal2_binary(installed_app, UNIVERSAL2_SLICES)
    installed_launcher_verification = verify_universal2_binary(
        installed_launcher, UNIVERSAL2_SLICES
    )
    codesign_app_bundle(dest_app)

    return {
        "installed": dest_app.as_posix(),
        "source_bundle": bundle_dir.as_posix(),
        "app_executable": installed_app.as_posix(),
        "app_executable_sha256": sha256_file(installed_app),
        "launcher_executable": installed_launcher.as_posix(),
        "launcher_executable_sha256": sha256_file(installed_launcher),
        "verification": installed_verification,
        "launcher_verification": installed_launcher_verification,
        "source_verification": verification,
        "source_launcher_verification": launcher_verification,
        "ini": neighbour_ini.as_posix(),
        "ini_created": ini_created,
    }


def _main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Build bare Mac executable and package NeoCSCP .app bundle with .rc-derived icon."
    )
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_pkg = sub.add_parser("package", help="Package an existing bare binary into a .app bundle")
    p_pkg.add_argument("--machine", required=True)
    p_pkg.add_argument("--binary", required=True)
    p_pkg.add_argument("--out-dir", required=True)
    p_pkg.add_argument("--rc-dir", default="src/res")
    p_pkg.add_argument("--app-name", default=None)
    p_pkg.add_argument("--executable-name", default=None)
    p_pkg.add_argument("--bundle-id", default=None)
    p_pkg.add_argument("--display-name", default=None)
    p_pkg.add_argument("--icns-file", default=None)
    p_pkg.add_argument("--png-out", default=None)
    p_pkg.add_argument("--manifest-out", default=None)

    p_bld = sub.add_parser(
        "build-x1turbo",
        help="Build x1turbo bare executable and (unless --bare-only) its .app bundle",
    )
    p_bld.add_argument("--out-dir", required=True)
    p_bld.add_argument("--obj-dir", default=None)
    p_bld.add_argument("--bare-out", default=None)
    p_bld.add_argument("--rc-dir", default="src/res")
    p_bld.add_argument("--app-name", default="x1turbo")
    p_bld.add_argument("--bundle-id", default="jp.neocscp.mac.x1turbo")
    p_bld.add_argument("--display-name", default=None)
    p_bld.add_argument("--bare-only", action="store_true")
    p_bld.add_argument("--reuse-objects", action="store_true")
    p_bld.add_argument("--compile-log", default=None)
    p_bld.add_argument("--png-out", default=None)
    p_bld.add_argument("--manifest-out", default=None)

    p_u2 = sub.add_parser(
        "build-x1turbo-universal2",
        help="Build the x1turbo app as Universal 2 (x86_64 min 10.15 + arm64 min 11.0)",
    )
    p_u2.add_argument("--out-dir", required=True)
    p_u2.add_argument("--obj-dir", default=None)
    p_u2.add_argument("--rc-dir", default="src/res")
    p_u2.add_argument("--app-name", default="x1turbo")
    p_u2.add_argument("--bundle-id", default="jp.neocscp.mac.x1turbo")
    p_u2.add_argument("--display-name", default=None)
    p_u2.add_argument("--icns-file", default=None,
                      help="reuse an already verified ICNS when iconutil is unavailable")
    p_u2.add_argument("--launcher-source", default=None)
    p_u2.add_argument("--reuse-objects", action="store_true")
    p_u2.add_argument("--no-sign", action="store_true")
    p_u2.add_argument("--png-out", default=None)
    p_u2.add_argument("--manifest-out", default=None)

    p_l89 = sub.add_parser("install-l89", help="Install a built L89 app only into Legacy89DiskKit")
    p_l89.add_argument("--bundle", required=True)

    p_ver = sub.add_parser(
        "verify-universal2",
        help="Verify that a Mach-O is a fat binary with the expected per-slice minimum OS",
    )
    p_ver.add_argument("--binary", required=True)
    p_ver.add_argument("--json", action="store_true")

    p_dep = sub.add_parser(
        "deploy",
        help="Install a verified Universal 2 bundle as the standing resident app",
    )
    p_dep.add_argument("--bundle", required=True)
    p_dep.add_argument("--dest", required=True)
    p_dep.add_argument("--executable-name", default="x1turbo")
    p_dep.add_argument("--manifest-out", default=None)

    args = parser.parse_args(argv)
    if args.cmd == "package":
        manifest = package_mac_app(
            machine=args.machine,
            binary=Path(args.binary),
            out_dir=Path(args.out_dir),
            rc_dir=Path(args.rc_dir),
            app_name=args.app_name,
            executable_name=args.executable_name,
            bundle_id=args.bundle_id,
            display_name=args.display_name,
            icns_file=Path(args.icns_file) if args.icns_file else None,
            png_out=Path(args.png_out) if args.png_out else None,
            manifest_out=Path(args.manifest_out) if args.manifest_out else None,
        )
        b = manifest["bundle"]
        icon = manifest["icon"]
        if "reused_icns" in icon:
            print(f"PACKAGED {b['path']} (exec={b['CFBundleExecutable']} reused_icns={icon['reused_icns']})")
        else:
            rc_res = icon["rc_resolution"]
            ver = icon["verification"]
            print(
                f"PACKAGED {b['path']} (exec={b['CFBundleExecutable']} "
                f"icon={b['CFBundleIconFile']}.icns from {rc_res['rc_path']}:{rc_res['line_number']} "
                f"-> {rc_res['ico_path']} pixels={ver['exact_rgba_matches']}/{ver['total_pixels']})"
            )
        return 0

    if args.cmd == "build-x1turbo":
        out_dir = Path(args.out_dir)
        obj_dir = Path(args.obj_dir) if args.obj_dir else (out_dir / "obj")
        bare_out = Path(args.bare_out) if args.bare_out else (out_dir / "bin" / "x1turbo")
        compile_info = compile_x1turbo_bare(
            obj_dir=obj_dir,
            bare_out=bare_out,
            log_out=Path(args.compile_log) if args.compile_log else None,
            reuse_objects=args.reuse_objects,
        )
        if args.bare_only:
            print(
                f"BUILT_BARE {compile_info['bare_binary']} "
                f"(sha256={compile_info['bare_binary_sha256'][:16]})"
            )
            return 0
        manifest = package_mac_app(
            machine="x1turbo",
            binary=bare_out,
            out_dir=out_dir,
            rc_dir=Path(args.rc_dir),
            app_name=args.app_name,
            executable_name="x1turbo",
            bundle_id=args.bundle_id,
            display_name=args.display_name,
            png_out=Path(args.png_out) if args.png_out else None,
            manifest_out=Path(args.manifest_out) if args.manifest_out else None,
        )
        b = manifest["bundle"]
        print(
            f"BUILT_APP {b['path']} + BARE {compile_info['bare_binary']} "
            f"(CFBundleIconFile={b['CFBundleIconFile']})"
        )
        return 0

    if args.cmd == "install-l89":
        manifest = install_l89_bundle(Path(args.bundle))
        print(f"INSTALLED_L89 {manifest['app']} sha256={manifest['binary_sha256']}")
        return 0

    if args.cmd == "build-x1turbo-universal2":
        record = build_x1turbo_universal2(
            out_dir=Path(args.out_dir),
            obj_dir=Path(args.obj_dir) if args.obj_dir else None,
            rc_dir=Path(args.rc_dir),
            app_name=args.app_name,
            executable_name="x1turbo",
            bundle_id=args.bundle_id,
            display_name=args.display_name,
            icns_file=Path(args.icns_file) if args.icns_file else None,
            launcher_source=Path(args.launcher_source) if args.launcher_source else None,
            reuse_objects=args.reuse_objects,
            sign=not args.no_sign,
            png_out=Path(args.png_out) if args.png_out else None,
            manifest_out=Path(args.manifest_out) if args.manifest_out else None,
        )
        fat = record["fat_binary"]
        ver = record["verification"]
        slices = " ".join(
            f"{arch}={entry['observed_min_macos']}"
            for arch, entry in ver["slices"].items()
        )
        print(
            f"BUILT_UNIVERSAL2 {record['bundle']['path']} "
            f"archs={fat['lipo_info']} slices[{slices}] "
            f"sha256={fat['sha256'][:16]}"
        )
        return 0

    if args.cmd == "verify-universal2":
        result = verify_universal2_binary(Path(args.binary), UNIVERSAL2_SLICES)
        if args.json:
            print(json.dumps(result, indent=2, ensure_ascii=False))
        else:
            slices = " ".join(
                f"{arch}={entry['observed_min_macos']}"
                for arch, entry in result["slices"].items()
            )
            print(f"VERIFIED_UNIVERSAL2 {result['binary']} {result['lipo_info']} [{slices}]")
        return 0

    if args.cmd == "deploy":
        record = deploy_app_bundle(
            bundle_dir=Path(args.bundle),
            dest_app=Path(args.dest),
            executable_name=args.executable_name,
        )
        ver = record["verification"]
        slices = " ".join(
            f"{arch}={entry['observed_min_macos']}"
            for arch, entry in ver["slices"].items()
        )
        print(
            f"DEPLOYED {record['installed']} "
            f"archs={ver['lipo_info']} slices[{slices}] "
            f"sha256={record['app_executable_sha256'][:16]}"
        )
        if args.manifest_out:
            manifest_out = Path(args.manifest_out)
            manifest_out.parent.mkdir(parents=True, exist_ok=True)
            manifest_out.write_text(
                json.dumps(record, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
            )
        return 0

    return 2


if __name__ == "__main__":
    sys.exit(_main())
