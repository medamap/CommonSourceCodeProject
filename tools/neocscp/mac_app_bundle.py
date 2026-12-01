"""Build and package NeoCSCP macOS bare executables and .app bundles.

Keeps the bare executable build path intact for fixtures and tests while
producing a proper macOS .app bundle whose CFBundleIconFile and .icns resource
are mechanically derived from src/res/{machine}.rc (IDI_ICON1 -> .ico).
"""

from __future__ import annotations

import argparse
import json
import os
import plistlib
import re
import shutil
import stat
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path, PureWindowsPath
from typing import Dict, List, Optional, Sequence

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
    from neocscp.mac_app_icon import (
        convert_machine_icon,
        resolve_icon_from_rc,
        sha256_file,
    )
else:
    from .mac_app_icon import (
        convert_machine_icon,
        resolve_icon_from_rc,
        sha256_file,
    )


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
    "NeoCSCP/platform/mac/mac_core_osd.cpp",
    "NeoCSCP/platform/mac/mac_step.cpp",
    "NeoCSCP/platform/mac/mac_cp_base.cpp",
    "NeoCSCP/platform/mac/mac_cp_common_ops.cpp",
    "NeoCSCP/platform/mac/mac_cp_observe.cpp",
    "NeoCSCP/platform/mac/mac_cp_control.cpp",
    "NeoCSCP/platform/mac/mac_cp_media.cpp",
    "NeoCSCP/platform/mac/mac_cp_device_catalog.cpp",
    "NeoCSCP/platform/mac/mac_events.cpp",
    "NeoCSCP/platform/mac/mac_events_gui.cpp",
    "NeoCSCP/platform/mac/mac_events_board.cpp",
    "NeoCSCP/platform/mac/mac_menu_data.cpp",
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
)


def _run_checked(cmd: Sequence[str], log_lines: Optional[List[str]] = None) -> None:
    if log_lines is not None:
        log_lines.append("+ " + " ".join(cmd))
    proc = subprocess.run(cmd, capture_output=True, text=True)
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


def compile_x1turbo_bare(
    obj_dir: Path,
    bare_out: Path,
    log_out: Optional[Path] = None,
    reuse_objects: bool = False,
) -> Dict[str, object]:
    """Compile production x1turbo bare executable (no test seams, generated config)."""
    obj_dir.mkdir(parents=True, exist_ok=True)
    bare_out.parent.mkdir(parents=True, exist_ok=True)

    cxxflags = ["-std=c++17", "-Wall", "-Wextra", "-Werror"]
    objcxxflags = cxxflags + ["-fobjc-arc", "-fobjc-exceptions"]
    neo_includes = [
        "-INeoCSCP/include",
        "-INeoCSCP",
        "-INeoCSCP/render",
        "-INeoCSCP/platform/mac",
    ]
    core_common = [
        "-std=c++17",
        "-Wno-register",
        "-D_X1TURBO=1",
        "-D_ftprintf=fprintf",
        "-DNEO_MAC_GENERATED_CONFIG=1",
        "-U_USE_AGAR",
        "-U_USE_QT",
        "-UUSE_SHARED_DLL",
        "-U__ANDROID__",
        "-U_WIN32",
        "-INeoCSCP/src/wasm/x1turbo/src",
        "-Isrc",
        "-INeoCSCP/platform/mac/compat/include",
        "-include",
        "NeoCSCP/platform/mac/compat/include/neo_mac_core_osd.h",
    ]
    core_flags = core_common + [
        "-include",
        "NeoCSCP/platform/mac/compat/include/neo_mac_core_config.h",
    ]
    core_bridge_extra = [
        "-D_X1TURBO=1",
        "-DNEO_MAC_GENERATED_CONFIG=1",
        "-INeoCSCP/src/wasm/x1turbo/src",
        "-Isrc",
        "-INeoCSCP/platform/mac/compat/include",
    ]

    log_lines: List[str] = []
    link_objs: List[str] = []

    def compile_one(cmd: List[str], out_obj: Path) -> None:
        if reuse_objects and out_obj.is_file():
            log_lines.append(f"# reuse {out_obj.as_posix()}")
        else:
            _run_checked(cmd + ["-o", str(out_obj)], log_lines)
        link_objs.append(str(out_obj))

    gen_cfg_obj = obj_dir / "generated_config.o"
    compile_one(
        ["clang++", *core_common, "-c", "NeoCSCP/src/wasm/x1turbo/src/config.cpp"],
        gen_cfg_obj,
    )

    for src in X1TURBO_CORE_SOURCES:
        obj = obj_dir / f"core_{Path(src).stem}.o"
        compile_one(["clang++", *core_flags, "-c", src], obj)

    for src in MAC_NEO_SOURCES:
        stem = Path(src).stem
        extra = core_bridge_extra if stem in ("mac_core_osd", "mac_vm_x1", "mac_vm_device_catalog") else []
        obj = obj_dir / f"{stem}.o"
        compile_one(["clang++", *cxxflags, *neo_includes, *extra, "-c", src], obj)

    for src in MAC_MM_SOURCES:
        stem = Path(src).stem
        if stem == "mac_main":
            # Also build the no-entry object so fixtures can link without main().
            no_entry_obj = obj_dir / "mac_main.o"
            if not (reuse_objects and no_entry_obj.is_file()):
                _run_checked(
                    [
                        "clang++",
                        *objcxxflags,
                        *neo_includes,
                        "-DNEO_MAC_MAIN_NO_ENTRY",
                        "-c",
                        src,
                        "-o",
                        str(no_entry_obj),
                    ],
                    log_lines,
                )
            entry_obj = obj_dir / "mac_main_entry.o"
            compile_one(["clang++", *objcxxflags, *neo_includes, "-c", src], entry_obj)
        else:
            obj = obj_dir / f"{stem}.o"
            compile_one(["clang++", *objcxxflags, *neo_includes, "-c", src], obj)

    _run_checked(
        ["clang++", *objcxxflags, *link_objs, *MAC_FRAMEWORKS, "-o", str(bare_out)],
        log_lines,
    )

    if log_out is not None:
        log_out.parent.mkdir(parents=True, exist_ok=True)
        log_out.write_text("\n".join(log_lines) + "\n", encoding="utf-8")

    return {
        "bare_binary": bare_out.as_posix(),
        "bare_binary_sha256": sha256_file(bare_out),
        "obj_dir": obj_dir.as_posix(),
        "object_count": len(link_objs),
    }


def package_mac_app(
    machine: str,
    binary: Path,
    out_dir: Path,
    rc_dir: Path = Path("src/res"),
    app_name: Optional[str] = None,
    executable_name: Optional[str] = None,
    bundle_id: Optional[str] = None,
    version: str = "1.0",
    build_version: str = "1",
    png_out: Optional[Path] = None,
    manifest_out: Optional[Path] = None,
) -> Dict[str, object]:
    """Create a macOS .app bundle from an existing bare executable and {machine}.rc icon."""
    if not binary.is_file():
        raise FileNotFoundError(f"bare executable not found: {binary}")

    app_base = app_name or machine
    exec_name = executable_name or machine
    bid = bundle_id or f"jp.neocscp.mac.{machine}"
    root = Path(__file__).resolve().parents[2]
    device_name = resolve_device_name(machine, root)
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
    bundle_exec = macos_dir / exec_name
    shutil.copy2(binary, bundle_exec)
    mode = bundle_exec.stat().st_mode
    bundle_exec.chmod(mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    # 4. Generate and pixel-verify .icns in Contents/Resources/{icon_stem}.icns.
    icns_path = resources_dir / f"{icon_stem}.icns"
    icon_record = convert_machine_icon(
        machine=icon_target,
        icns_out=icns_path,
        rc_dir=rc_dir,
        png_out=png_out,
        manifest_out=None,
    )

    # 4.5. Copy the home-assets tool into Resources (TEM-0173): the
    # shell runs it when the home misses its IPL ROM or fonts.
    assets_tool = root / "tools" / "neocscp" / "home_assets" / "neocscp_home_assets.py"
    if assets_tool.is_file():
        shutil.copy2(assets_tool, resources_dir / "neocscp_home_assets.py")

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
        "CFBundleShortVersionString": version,
        "CFBundleVersion": build_version,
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
    if bare_sha != bundle_exec_sha:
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
    }

    if manifest_out is not None:
        manifest_out.parent.mkdir(parents=True, exist_ok=True)
        manifest_out.write_text(
            json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )
    return manifest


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
    p_bld.add_argument("--bare-only", action="store_true")
    p_bld.add_argument("--reuse-objects", action="store_true")
    p_bld.add_argument("--compile-log", default=None)
    p_bld.add_argument("--png-out", default=None)
    p_bld.add_argument("--manifest-out", default=None)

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
            png_out=Path(args.png_out) if args.png_out else None,
            manifest_out=Path(args.manifest_out) if args.manifest_out else None,
        )
        b = manifest["bundle"]
        rc_res = manifest["icon"]["rc_resolution"]
        ver = manifest["icon"]["verification"]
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
            png_out=Path(args.png_out) if args.png_out else None,
            manifest_out=Path(args.manifest_out) if args.manifest_out else None,
        )
        b = manifest["bundle"]
        print(
            f"BUILT_APP {b['path']} + BARE {compile_info['bare_binary']} "
            f"(CFBundleIconFile={b['CFBundleIconFile']})"
        )
        return 0

    return 2


if __name__ == "__main__":
    sys.exit(_main())
