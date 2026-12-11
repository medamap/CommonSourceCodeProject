"""Mechanical derivation of the canonical machine list and of per-machine build plans.

TEM-0234.  Nothing in this module names a machine: every fact is derived
from the files of the checkout.

  * ``readme.txt``                  -> the canonical machine list (the
    122 emulators the boss asks for).  The list is the emulator entries of
    the readme (manufacturer section + project name + description).
  * ``vc++2017/{machine}.vcxproj``  -> the preprocessor definitions of the
    build target, the composition of the core sources, and the resource
    script of the machine.
  * ``src/vm/{machine}/``           -> the machine specific core sources that
    the vcxproj of the machine compiles (the vcxproj list is the authority;
    the directory is the cross check).
  * ``src/res/{machine}.rc``        -> the icon resource of the machine.

The plan of a machine therefore answers: which core sources, which
preprocessor definitions, which config translation unit, and which frontend
sources belong to that machine.
"""

from __future__ import annotations

import os
import re
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

# Definitions that only mean "this is a Windows/MSVC build".  They are
# dropped: the mac build defines its own platform macros.
WINDOWS_ONLY_DEFINES = frozenset({
    "WIN32", "WIN64", "_WINDOWS", "_WIN32", "_DEBUG", "NDEBUG", "_CONSOLE",
    "_MSC_VER", "_M_IX86", "_M_X64", "_M_AMD64", "_DLL", "_UNICODE",
})

# Source directories of the core that belong to a platform frontend and are
# therefore not part of the portable core of a machine.
PLATFORM_SOURCE_PREFIXES = (
    "src/win32/", "src/Android/", "src/qt/", "src/agar/", "src/wasm/",
)

# The configuration translation unit of the core.  It is selected per
# machine by the config plan, never by the source list of the vcxproj.
CORE_CONFIG_SOURCE = "src/config.cpp"

ANNOTATION_RE = re.compile(r"\((?:by|work in progress)[^)]*\)", re.I)
PROJECT_PREFIXES = ("yaya", "ya", "Emu")

# The generated artifacts of a machine (TEM-0238, pass 1).  A machine without
# them has no plan: the silent fallback to the legacy config translation
# unit is abolished.
GENERATED_CONFIG_DIR = Path("NeoCSCP/src/wasm")
GENERATED_CONFIG_HEADER = "config.h"
GENERATED_CONFIG_SOURCE = "config.cpp"
GENERATED_DEVICE_HEADER = "machine_devices.h"


class PlanError(Exception):
    """The build plan of a machine cannot be derived.

    The reason of the error is the reason of the machine in the ledger: the
    driver never substitutes another machine's artifacts.
    """


def normalize(text: str) -> str:
    """Fold a name to its comparable form (letters, digits, '+' as 'plus')."""
    out: List[str] = []
    for char in text.lower():
        if char.isalnum():
            out.append(char)
        elif char == "+":
            out.append("plus")
    return "".join(out)


def strip_annotation(text: str) -> str:
    return ANNOTATION_RE.sub(" ", text).strip()


def strip_project_prefix(name: str) -> str:
    """Remove the project-name prefix of a readme entry ('yaya', 'ya', 'Emu', 'e')."""
    for prefix in PROJECT_PREFIXES:
        if name.startswith(prefix) and len(name) > len(prefix):
            return name[len(prefix):]
    if name.startswith("e") and len(name) > 1 and name[1].isupper():
        return name[1:]
    return name


def _vcxproj_path(raw: str) -> str:
    return raw.replace("\\", "/").replace("../", "").lower()


def readme_machines(root: Path) -> List[Dict[str, object]]:
    """Return the canonical machine list of the checkout (readme.txt)."""
    text = (root / "readme.txt").read_bytes().decode("utf-8", errors="replace")
    entries: List[Dict[str, object]] = []
    manufacturer = ""
    for lineno, line in enumerate(text.splitlines(), 1):
        if line.startswith("\t") and line.strip() and not line.startswith("\t\t"):
            manufacturer = line.strip()
            continue
        if line.startswith("--- How to build"):
            break
        if not re.match(r"^\t\t\S", line):
            continue
        parts = [part for part in line.rstrip().split("\t") if part.strip()]
        if len(parts) < 2:
            continue
        entries.append({
            "readme_line": lineno,
            "manufacturer": manufacturer,
            "project_name": parts[0].strip(),
            "description": parts[1].strip(),
        })
    return entries


def vcxproj_definitions(root: Path, machine: str) -> List[str]:
    """Return the preprocessor definitions of the vcxproj of a machine."""
    project = root / "vc++2017" / f"{machine}.vcxproj"
    doc = ET.parse(project)
    found: List[str] = []
    for element in doc.iterfind(".//{*}ItemDefinitionGroup/{*}ClCompile/{*}PreprocessorDefinitions"):
        for token in (element.text or "").split(";"):
            token = token.strip()
            if not token or token.startswith("%(") or token.startswith("$(") or "(" in token:
                continue
            if token not in found:
                found.append(token)
    return found


def vcxproj_sources(root: Path, machine: str) -> List[str]:
    """Return the compile list of the vcxproj of a machine (repo relative)."""
    project = root / "vc++2017" / f"{machine}.vcxproj"
    doc = ET.parse(project)
    sources: List[str] = []
    for element in doc.iterfind(".//{*}ItemGroup/{*}ClCompile"):
        include = element.attrib.get("Include")
        if not include:
            continue
        relative = _vcxproj_path(include)
        if relative not in sources:
            sources.append(relative)
    return sources


def vcxproj_resources(root: Path, machine: str) -> List[str]:
    """Return the resource scripts of the vcxproj of a machine."""
    project = root / "vc++2017" / f"{machine}.vcxproj"
    doc = ET.parse(project)
    resources: List[str] = []
    for element in doc.iterfind(".//{*}ItemGroup/{*}ResourceCompile"):
        include = element.attrib.get("Include")
        if not include:
            continue
        relative = _vcxproj_path(include)
        if relative not in resources:
            resources.append(relative)
    return resources


def _device_name(root: Path, machine: str) -> Tuple[str, str]:
    """Return the (DEVICE_NAME, CONFIG_NAME) of a machine via vm.h."""
    from .resolve_machine_name import resolve, vm_dispatch

    dispatch = vm_dispatch(root / "src" / "vm" / "vm.h")
    result = resolve(root, machine, dispatch)
    if result["status"] != "resolved":
        raise ValueError(
            f"{machine}: DEVICE_NAME/CONFIG_NAME not resolved: {result['reason']}")
    return result["device_name"], result["config_name"]


def _manufacturer_aliases(entries: Sequence[Dict[str, object]]) -> List[str]:
    aliases: List[str] = []
    for entry in entries:
        manufacturer = str(entry["manufacturer"])
        for alias in manufacturer.split("/"):
            alias = alias.strip()
            if alias and alias not in aliases:
                aliases.append(alias)
    return aliases


def _model_of(device_name: str, aliases: Sequence[str]) -> str:
    """Remove the manufacturer prefix of a DEVICE_NAME."""
    best = ""
    lowered = device_name.lower()
    for alias in aliases:
        if lowered.startswith(alias.lower() + " ") and len(alias) > len(best):
            best = alias
    if best:
        return device_name[len(best):].strip()
    return device_name


def _target_forms(device_name: str, aliases: Sequence[str]) -> List[Tuple[str, int]]:
    """Return the comparable forms of a DEVICE_NAME with their rank."""
    model = _model_of(device_name, aliases)
    forms: List[Tuple[str, int]] = []

    def add(text: str, rank: int) -> None:
        value = normalize(text)
        if value and (value, rank) not in forms:
            forms.append((value, rank))

    for text, rank in ((model, 0), (model, 1)):
        plain = re.sub(r"\s*\([^)]*\)", "", text).strip()
        if rank == 0:
            add(plain.split(" with ")[0], 0)
            add(plain, 1)
        else:
            add(plain, 2)
    add(re.sub(r"\s*\([^)]*\)", "", model).split(" with ")[0], 0)
    add(re.sub(r"\s*\([^)]*\)", "", device_name).split(" with ")[0], 3)
    add(re.sub(r"\s*\([^)]*\)", "", device_name), 4)
    return forms


def _entry_keys(entry: Dict[str, object]) -> List[Tuple[int, str]]:
    """Return the comparable keys of a readme entry with their key index."""
    keys: List[Tuple[int, str]] = []
    description = strip_annotation(str(entry["description"]))
    for alternative in description.split("/"):
        alternative = alternative.strip()
        if alternative:
            keys.append((len(keys), normalize(alternative)))
    # The description as a whole (its '/' separators removed) is a key too:
    # 'PC/JX' and 'PC-9801E/F/M' are one model name, not two alternatives.
    whole = normalize(description.replace("/", " "))
    if whole:
        keys.append((len(keys), whole))
    project = strip_project_prefix(str(entry["project_name"]))
    keys.append((len(keys), normalize(project)))
    return keys


def resolve_canonical_machines(root: Path) -> List[Dict[str, object]]:
    """Map every readme entry to the build target that implements it.

    The mapping is mechanical: the readme entry (manufacturer, project name,
    description) is compared with the DEVICE_NAME of every vcxproj, which
    is itself derived from the vcxproj definitions and src/vm/vm.h.
    """
    entries = readme_machines(root)
    aliases = _manufacturer_aliases(entries)
    targets: Dict[str, Dict[str, object]] = {}
    for project in sorted((root / "vc++2017").glob("*.vcxproj")):
        machine = project.stem
        device_name, config_name = _device_name(root, machine)
        targets[machine] = {
            "machine": machine,
            "device_name": device_name,
            "config_name": config_name,
            "forms": _target_forms(device_name, aliases),
        }

    resolved: List[Dict[str, object]] = []
    for entry in entries:
        keys = _entry_keys(entry)
        best: Optional[Tuple[Tuple[int, int], Tuple[int, str], Dict[str, object]]] = None
        for machine in sorted(targets):
            target = targets[machine]
            for form, rank in target["forms"]:
                for key_index, key in keys:
                    if form != key or not key:
                        continue
                    score = (rank, key_index)
                    tiebreak = (len(machine), machine)
                    if best is None or (score, tiebreak) < (best[0], best[1]):
                        best = (score, tiebreak, target)
        record = {
            "readme_line": entry["readme_line"],
            "manufacturer": entry["manufacturer"],
            "project_name": entry["project_name"],
            "description": entry["description"],
        }
        if best is None:
            record.update({"status": "unresolved", "machine": None, "reason":
                           "no vcxproj DEVICE_NAME matches the readme entry"})
        else:
            target = best[2]
            record.update({
                "status": "resolved",
                "machine": target["machine"],
                "device_name": target["device_name"],
                "config_name": target["config_name"],
            })
        resolved.append(record)
    return resolved


@dataclass
class ConfigPlan:
    """How the config translation unit of a machine is obtained."""

    mode: str                       # "generated"
    source: str                     # repo relative config translation unit
    header: str                     # repo relative config header
    include_dir: Optional[str]      # include directory of the config header
    prelude: Optional[str]          # force included prelude (repo relative)
    generated_prelude: Optional[str] = None
    device_header: Optional[str] = None    # repo relative device set header
    device_keys: List[str] = field(default_factory=list)


@dataclass
class MachinePlan:
    """The complete, mechanically derived build plan of one machine."""

    machine: str
    device_name: str
    config_name: str
    defines: List[str] = field(default_factory=list)
    bridge_defines: List[str] = field(default_factory=list)
    undefines: List[str] = field(default_factory=list)
    core_sources: List[str] = field(default_factory=list)
    vm_sources: List[str] = field(default_factory=list)
    config: Optional[ConfigPlan] = None
    frontend_sources: List[str] = field(default_factory=list)
    frontend_excluded: Dict[str, str] = field(default_factory=dict)
    objcxx_sources: List[str] = field(default_factory=list)
    resource_script: Optional[str] = None

    def as_dict(self) -> Dict[str, object]:
        return {
            "machine": self.machine,
            "device_name": self.device_name,
            "config_name": self.config_name,
            "defines": list(self.defines),
            "bridge_defines": list(self.bridge_defines),
            "undefines": list(self.undefines),
            "core_sources": list(self.core_sources),
            "vm_sources": list(self.vm_sources),
            "config": self.config.__dict__ if self.config else None,
            "frontend_sources": list(self.frontend_sources),
            "frontend_excluded": dict(self.frontend_excluded),
            "objcxx_sources": list(self.objcxx_sources),
            "resource_script": self.resource_script,
        }


GENERATED_CONFIG_DIR = Path("NeoCSCP/src/wasm")


def machine_defines(root: Path, machine: str) -> List[str]:
    """Return the compiler definitions of a machine, derived from its vcxproj.

    The Windows only definitions are dropped: the port defines its own
    platform macros.
    """
    raw = vcxproj_definitions(root, machine)
    defines: List[str] = []
    for token in raw:
        if token.split("=", 1)[0] in WINDOWS_ONLY_DEFINES:
            continue
        defines.append(f"-D{token}" if "=" in token else f"-D{token}=1")
    return defines


def device_keys_of_sources(vm_sources: Sequence[str]) -> List[str]:
    """Return the device keys of the core sources of a machine.

    The key of a device is its path under ``src/vm`` without the extension
    (``mb8877``, ``x1/iobus``).  The set is the device set of the machine:
    the devices the own vcxproj of the machine compiles.
    """
    keys: List[str] = []
    for source in vm_sources:
        if not source.startswith("src/vm/"):
            continue
        key = source[len("src/vm/"):]
        for suffix in (".cpp", ".c", ".cc"):
            if key.endswith(suffix):
                key = key[: -len(suffix)]
                break
        if key and key not in keys:
            keys.append(key)
    return sorted(keys)


_CHIP_KEYS_CACHE: Dict[str, frozenset] = {}


def core_device_keys(root: Path) -> frozenset:
    """Return the device headers of the core.

    A core header is a *device* header when it declares a class that derives
    from ``DEVICE``: the device of the machine.  The key of a device header
    is its path under ``src/vm`` without the extension (``mb8877``,
    ``x1/iobus``).  A core header that is not a device header (the base
    classes, the VM template) is shared by every machine and is never a
    dependency of a frontend file.
    """
    key = str(root)
    cached = _CHIP_KEYS_CACHE.get(key)
    if cached is not None:
        return cached
    keys = set()
    vm_root = root / "src" / "vm"
    pattern = re.compile(r"class\s+[A-Za-z_]\w*\s*:\s*public\s+DEVICE\b")
    if vm_root.is_dir():
        for path in vm_root.rglob("*.h"):
            try:
                text = path.read_bytes().decode("utf-8", errors="replace")
            except OSError:
                continue
            if pattern.search(text):
                relative = path.relative_to(vm_root).as_posix()
                if relative.endswith(".h"):
                    relative = relative[:-2]
                keys.add(relative)
    result = frozenset(keys)
    _CHIP_KEYS_CACHE[key] = result
    return result


def _generated_config(root: Path, machine: str) -> ConfigPlan:
    """Return the config plan of a machine, or fail with the reason.

    TEM-0238: the silent fallback to the legacy config translation unit is
    abolished.  A machine without generated artifacts has no plan.
    """
    base = root / GENERATED_CONFIG_DIR / machine / "src"
    header = base / GENERATED_CONFIG_HEADER
    source = base / GENERATED_CONFIG_SOURCE
    devices = base / GENERATED_DEVICE_HEADER
    missing = [path for path in (header, source, devices) if not path.is_file()]
    if missing:
        listed = ", ".join(path.relative_to(root).as_posix() for path in missing)
        raise PlanError(
            f"{machine}: the generated artifacts are missing ({listed}); "
            f"the pass 1 generation (tools/neocscp/machine_generation.py) "
            f"has to run for this machine before its plan exists"
        )
    return ConfigPlan(
        mode="generated",
        source=(GENERATED_CONFIG_DIR / machine / "src" / GENERATED_CONFIG_SOURCE).as_posix(),
        header=(GENERATED_CONFIG_DIR / machine / "src" / GENERATED_CONFIG_HEADER).as_posix(),
        include_dir=(GENERATED_CONFIG_DIR / machine / "src").as_posix(),
        prelude=None,
        device_header=(GENERATED_CONFIG_DIR / machine / "src" / GENERATED_DEVICE_HEADER).as_posix(),
        device_keys=device_keys_of_sources([
            source for source in vcxproj_sources(root, machine)
            if source.startswith("src/vm/")
        ]),
    )


def _frontend_core_includes(text: str) -> List[Tuple[str, bool]]:
    """Return the core dependencies of a frontend source.

    Every entry is the device key of a core include and whether the include
    is *unconditional* (outside every preprocessor conditional).  A frontend
    file whose machine specific parts sit behind a ``#if`` adapts per
    machine through defines: it is compiled for every machine.
    """
    dependencies: List[Tuple[str, bool]] = []
    depth = 0
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.startswith("#if"):
            depth += 1
            continue
        if stripped.startswith("#endif"):
            depth = max(0, depth - 1)
            continue
        match = re.match(r'#\s*include\s*"vm/([^"]+)"', stripped)
        if not match:
            continue
        target = match.group(1)
        if target.endswith(".h"):
            target = target[:-2]
        dependencies.append((target, depth == 0))
    return dependencies


def _frontend_is_bridge(text: str) -> bool:
    return 'mac_core_bridge.hpp' in text


def build_machine_plan(
    root: Path,
    machine: str,
    frontend_sources: Sequence[str],
    objcxx_sources: Sequence[str] = (),
    mac_undefines: Sequence[str] = (),
    mac_defines: Sequence[str] = (),
    compat_include: str = "NeoCSCP/platform/mac/compat/include",
    mb8877_compat: Optional[bool] = None,
) -> MachinePlan:
    """Derive the build plan of a machine from the vcxproj and src/vm."""
    # Default to compat; NEOCSCP_MB8877_COMPAT=0 restores the original FDC.
    if mb8877_compat is None:
        mb8877_compat = (
            os.environ.get("NEOCSCP_MB8877_COMPAT", "1").strip().lower()
            in ("1", "true", "yes", "on")
            or any(d in ("-D_MB8877_COMPAT", "-D_MB8877_COMPAT=1") for d in mac_defines)
        )
    device_name, config_name = _device_name(root, machine)
    raw_defines = vcxproj_definitions(root, machine)
    machine_defines = [d for d in raw_defines if d.split("=", 1)[0] not in WINDOWS_ONLY_DEFINES]

    defines: List[str] = []
    for token in machine_defines:
        if "=" in token:
            defines.append(f"-D{token}")
        else:
            defines.append(f"-D{token}=1")

    sources = vcxproj_sources(root, machine)
    core_sources: List[str] = []
    vm_sources: List[str] = []
    for source in sources:
        if not source.startswith("src/"):
            continue
        if source.startswith(PLATFORM_SOURCE_PREFIXES):
            continue
        if source == CORE_CONFIG_SOURCE:
            continue
        if not (root / source).is_file():
            continue
        core_sources.append(source)
        if source.startswith("src/vm/"):
            vm_sources.append(source)

    # TEM-0238: no silent fallback.  A machine without generated artifacts
    # has no plan, and the reason goes to the ledger.
    config = _generated_config(root, machine)
    defines = defines + list(mac_defines) + ["-DNEO_MAC_GENERATED_CONFIG=1"]
    if mb8877_compat and "src/vm/mb8877.cpp" in core_sources:
        compat_source = "src/vm/mb8877_compat.cpp"
        if (root / compat_source).is_file():
            core_sources = [
                compat_source if source == "src/vm/mb8877.cpp" else source
                for source in core_sources
            ]
        if not any(d in ("-D_MB8877_COMPAT", "-D_MB8877_COMPAT=1") for d in defines):
            defines.append("-D_MB8877_COMPAT=1")
    bridge_defines = [d for d in defines if d not in mac_defines]
    if mb8877_compat and "src/vm/mb8877_compat.cpp" in core_sources:
        if not any(d in ("-D_MB8877_COMPAT", "-D_MB8877_COMPAT=1") for d in bridge_defines):
            bridge_defines.append("-D_MB8877_COMPAT=1")

    # The frontend selection (TEM-0238).  A frontend file is dropped only
    # when it *unconditionally* reaches into a core device that the machine
    # does not compile.  A file whose machine specific parts sit behind a
    # preprocessor conditional adapts per machine through defines and is
    # compiled for every machine: a text scan must not drop it.
    device_keys = core_device_keys(root)
    provided = set(device_keys_of_sources(vm_sources))
    frontend: List[str] = []
    excluded: Dict[str, str] = {}
    for source in frontend_sources:
        text = (root / source).read_bytes().decode("utf-8", errors="replace")
        missing: List[str] = []
        for key, unconditional in _frontend_core_includes(text):
            if not unconditional:
                continue
            if key not in device_keys:
                continue          # a shared core header, not a device
            if key in provided:
                continue          # the machine compiles the device
            missing.append(key)
        if missing:
            excluded[source] = "needs the core device(s) {} of another machine".format(
                ", ".join(sorted(missing)))
            continue
        frontend.append(source)

    resources = vcxproj_resources(root, machine)
    resource_script = None
    for resource in resources:
        if (root / resource).is_file():
            resource_script = resource
            break

    return MachinePlan(
        machine=machine,
        device_name=device_name,
        config_name=config_name,
        defines=defines,
        bridge_defines=bridge_defines,
        undefines=list(mac_undefines),
        core_sources=core_sources,
        vm_sources=vm_sources,
        config=config,
        frontend_sources=frontend,
        frontend_excluded=excluded,
        objcxx_sources=list(objcxx_sources),
        resource_script=resource_script,
    )
