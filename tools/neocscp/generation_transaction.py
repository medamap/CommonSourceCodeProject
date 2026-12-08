"""Atomically add config to the exact existing resource generation."""

import ctypes
import os
import shutil
import stat
import sys
import tempfile
from pathlib import Path

from .canonical import Refusal, sha, strict_load


def exchange_directories(a, b):
    libc = ctypes.CDLL(None, use_errno=True)
    if sys.platform == "darwin" and hasattr(libc, "renameatx_np"):
        call, fd = libc.renameatx_np, -2
    elif sys.platform.startswith("linux") and hasattr(libc, "renameat2"):
        call, fd = libc.renameat2, -100
    else:
        raise Refusal("ATOMIC_EXCHANGE_UNAVAILABLE", "no unsafe two-rename fallback", 12)
    call.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    call.restype = ctypes.c_int
    if call(fd, os.fsencode(a), fd, os.fsencode(b), 2) != 0:
        error = ctypes.get_errno()
        raise Refusal("ATOMIC_EXCHANGE_FAILED", os.strerror(error), 12)


def inspect_resource_generation(target, identity, expected_manifest_sha):
    target = Path(target)
    if target.is_symlink() or not target.is_dir():
        raise Refusal("GENERATION_PATH_ISOLATION", str(target), 12)
    files = {}
    for path in target.rglob("*"):
        mode = path.lstat().st_mode
        name = str(path.relative_to(target))
        if stat.S_ISDIR(mode) and name in {"src", "src/res"}:
            continue
        if not stat.S_ISREG(mode) or name not in {"resource-generation-manifest.json", "src/res/resource.h"}:
            raise Refusal("GENERATION_PATH_ISOLATION", str(path), 12)
        files[name] = path.read_bytes()
    if set(files) != {"resource-generation-manifest.json", "src/res/resource.h"}:
        raise Refusal("GENERATION_UNRELATED_OR_ALREADY_FINALIZED", "exact initial resource-only tree required", 20)
    if sha(files["resource-generation-manifest.json"]) != expected_manifest_sha:
        raise Refusal("STALE_GENERATION", "resource generation manifest hash", 20)
    manifest = strict_load(files["resource-generation-manifest.json"])
    if manifest.get("identity") != identity or manifest.get("adoption_performed") is not False:
        raise Refusal("GENERATION_IDENTITY_MISMATCH", "platform/frontend/machine/adoption", 20)
    if manifest["output_sha256"] != {"src/res/resource.h": sha(files["src/res/resource.h"])}:
        raise Refusal("STALE_GENERATION", "resource payload hash", 20)
    return files


def add_config_transaction(root, identity, expected_manifest_sha, additions, recheck, before_exchange=None):
    if identity["frontend"] != "gui":
        raise Refusal("FRONTEND_GENERATION_NOT_AUTHORIZED", "headless", 20)
    if set(additions) != {"src/config.cpp", "src/config.h", "generation-manifest.json"}:
        raise Refusal("GENERATION_ADDITION_SET_MISMATCH", "config pair and whole-generation manifest required", 10)
    root = Path(root).resolve(strict=True)
    target = root
    for component in ("NeoCSCP", "src", identity["platform"], identity["machine"]):
        if component in ("", ".", "..") or "/" in component or "\\" in component:
            raise Refusal("GENERATION_PATH_ISOLATION", component, 12)
        target = target / component
        if target.is_symlink():
            raise Refusal("GENERATION_PATH_ISOLATION", str(target), 12)
    lock = target.parent / ".publish-lock"
    try:
        lock.mkdir()
    except FileExistsError as exc:
        raise Refusal("OUTPUT_LOCKED", str(lock), 12) from exc
    stage = None
    try:
        original = inspect_resource_generation(target, identity, expected_manifest_sha)
        recheck()
        stage = Path(tempfile.mkdtemp(prefix=".config-staging-", dir=target.parent))
        for name, content in (original | additions).items():
            path = stage / name
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open("xb") as stream:
                stream.write(content); stream.flush(); os.fsync(stream.fileno())
            if path.read_bytes() != content:
                raise Refusal("BAD_HASH", name, 12)
        for directory in sorted((p for p in stage.rglob("*") if p.is_dir()), key=lambda p: len(p.parts), reverse=True)+[stage]:
            fd = os.open(directory, os.O_RDONLY)
            try:os.fsync(fd)
            finally:os.close(fd)
        if before_exchange:
            before_exchange()
        recheck()
        if inspect_resource_generation(target, identity, expected_manifest_sha) != original:
            raise Refusal("STALE_GENERATION", "resource changed before atomic exchange", 20)
        exchange_directories(stage, target)
        # After the single exchange, stage owns only the previous exact tree.
        # The preserved resource files are byte-identical in the new tree.
        fd = os.open(target.parent, os.O_RDONLY)
        try:os.fsync(fd)
        finally:os.close(fd)
        return {"target": str(target.relative_to(root)), "transaction": "atomic-directory-exchange",
                "resource_files_preserved": {name: sha(data) for name, data in original.items()},
                "added_files": {name: sha(data) for name, data in additions.items()}}
    finally:
        if stage is not None:
            shutil.rmtree(stage)
        lock.rmdir()
