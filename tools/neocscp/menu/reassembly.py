#!/usr/bin/env python3
"""The automatic reassembly of the split menu dataset (TEM-0302).

The single file `persistent/menu/draft-v7/menu-draft.json` is 105,262,378
bytes: it is over the single blob limit of the forge (100 MiB), so it is not
committed.  The dataset is preserved instead as the parts
`persistent/menu/draft-v7/split/part-aa` ... `part-af` (20 MiB each) with the
manifest `persistent/menu/draft-v7/split/manifest.md`, which records the size
and the SHA-256 of the original and of every part.

A checkout that has no original therefore has no dataset, and the build
stops on it: the freshness stage of the BuildBatch reads the original while
it regenerates the menu code and raises `FileNotFoundError` before the first
machine is built.

This module is the make-like resolution of that dependency: when the
original is there, nothing is done (the original is never overwritten); when
the original is absent and the parts are there, the parts are joined into
the original again and the joined bytes are accepted only when their size
and their SHA-256 are the ones the manifest records.  A mismatch is a
refusal: the joined bytes are thrown away and the build stops.

The rule is applied by the BuildBatch before the freshness stage judges the
chain and before any generator reads the original, so the two entry points
(`NeoCSCP/BuildBatch/build` and `NeoCSCP/BuildBatch/generate`) resolve the
dependency in the same way.

Usage:
    python3 -m tools.neocscp.menu.reassembly --root <checkout>
    python3 -m tools.neocscp.menu.reassembly --root <checkout> --check
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import re
import sys
from typing import Dict, List, Optional, Sequence, Tuple

if __package__ in (None, ""):
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[3]))
    __package__ = "tools.neocscp.menu"

from ..canonical import Refusal

REPO = pathlib.Path(__file__).resolve().parents[3]

#: The original dataset: the file the generators read.
DRAFT = pathlib.Path("persistent/menu/draft-v7/menu-draft.json")

#: The directory of the parts and of the manifest.
SPLIT_DIR = pathlib.Path("persistent/menu/draft-v7/split")

#: The manifest of the parts.
MANIFEST = SPLIT_DIR / "manifest.md"

#: The size of the block the parts are read and written with.
BLOCK = 1 << 20

#: The line of the manifest that carries the size of the original
#: (`- 元サイズ: 105262378 バイト`).
ORIGINAL_SIZE = re.compile(
    r"(?:元サイズ|original size)\s*[:：]?\s*(\d+)\s*(?:バイト|bytes)", re.IGNORECASE)

#: The line of the manifest that carries the digest of the original
#: (`- 元 SHA-256: 6d6df8d6...`).
ORIGINAL_DIGEST = re.compile(
    r"(?:元\s*|original\s*)sha-?256\s*[:：]?\s*([0-9a-f]{64})", re.IGNORECASE)

#: The lines of the manifest that carry a part
#: (`- part-aa: 20971520 バイト, SHA-256 efd9d206...`).
PART_LINE = re.compile(
    r"(part-[a-z0-9]+)\s*[:：]\s*(\d+)\s*(?:バイト|bytes)\s*,\s*"
    r"sha-?256\s*[:：]?\s*([0-9a-f]{64})",
    re.IGNORECASE)


def sha256_of(path: pathlib.Path) -> str:
    """The SHA-256 of a file, read in blocks."""
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while True:
            block = handle.read(BLOCK)
            if not block:
                break
            digest.update(block)
    return digest.hexdigest()


def parse_manifest(text: str) -> Tuple[int, str, List[Tuple[str, int, str]]]:
    """The size and the digest of the original and the parts of the manifest.

    The manifest is a Markdown file, so the facts are read from the lines
    that carry them.  A manifest that carries neither the size nor the
    digest of the original, or that carries no part, is a refusal: the
    dependency cannot be resolved without them.
    """
    size = ORIGINAL_SIZE.search(text)
    digest = ORIGINAL_DIGEST.search(text)
    if size is None or digest is None:
        raise Refusal(
            "MANIFEST_INCOMPLETE",
            "the manifest carries neither the size nor the digest of the original",
        )
    parts = [(name, int(part_size), part_digest)
             for name, part_size, part_digest in PART_LINE.findall(text)]
    if not parts:
        raise Refusal("MANIFEST_INCOMPLETE", "the manifest carries no part")
    return int(size.group(1)), digest.group(1), parts


def _part_path(split: pathlib.Path, name: str) -> pathlib.Path:
    return split / name


def _check_parts(split: pathlib.Path, parts: Sequence[Tuple[str, int, str]]) -> None:
    """The parts of the split directory are the ones the manifest records.

    Every part of the manifest must be there, with the size and the digest
    the manifest records, and the directory must hold no other part: the
    manifest is the record of the dataset, so a disagreement between the
    two is a drift and not something to guess around.
    """
    recorded = {name for name, _, _ in parts}
    present = {path.name for path in split.glob("part-*") if path.is_file()}
    if present - recorded:
        raise Refusal(
            "PART_SET_MISMATCH",
            f"the split directory holds a part the manifest does not record: "
            f"{', '.join(sorted(present - recorded))}",
        )
    for name, part_size, part_digest in parts:
        path = _part_path(split, name)
        if not path.is_file():
            raise Refusal("PART_MISSING", f"the part is absent: {path.as_posix()}")
        if path.stat().st_size != part_size:
            raise Refusal(
                "PART_SIZE_MISMATCH",
                f"the part does not have the size the manifest records: {path.as_posix()}",
            )
        if sha256_of(path) != part_digest:
            raise Refusal(
                "PART_DIGEST_MISMATCH",
                f"the part does not have the digest the manifest records: {path.as_posix()}",
            )


def reassemble(root: pathlib.Path = REPO, check: bool = False) -> Dict[str, object]:
    """The make-like resolution of the menu dataset.

    The original is left alone when it is there.  When it is absent, the
    parts of the split directory are joined into it again, and the joined
    bytes are accepted only when their size and their SHA-256 are the ones
    the manifest records.  A mismatch is a refusal: the joined bytes are
    thrown away and the caller stops.
    """
    root = pathlib.Path(root)
    draft = root / DRAFT
    split = root / SPLIT_DIR
    manifest = split / "manifest.md"

    if draft.is_file():
        return {
            "state": "present",
            "action": "none",
            "path": DRAFT.as_posix(),
            "note": "the original dataset is there: it is never overwritten",
        }

    if not manifest.is_file():
        raise Refusal(
            "DATASET_MISSING",
            f"the menu dataset is absent and there is no manifest to restore it from: "
            f"{MANIFEST.as_posix()}",
        )

    size, digest, parts = parse_manifest(manifest.read_text(encoding="utf-8"))
    _check_parts(split, parts)

    if check:
        return {
            "state": "restorable",
            "action": "none",
            "path": DRAFT.as_posix(),
            "size": size,
            "sha256": digest,
            "parts": [name for name, _, _ in parts],
            "note": "the parts match the manifest: the original would be restored",
        }

    draft.parent.mkdir(parents=True, exist_ok=True)
    # The joined bytes are written beside the original and moved into place
    # afterwards, so the original is never half written.
    staging = draft.with_name(f".{draft.name}.reassembly")
    joined = hashlib.sha256()
    written = 0
    try:
        with staging.open("wb") as out:
            for name, _, _ in parts:
                with _part_path(split, name).open("rb") as part:
                    while True:
                        block = part.read(BLOCK)
                        if not block:
                            break
                        out.write(block)
                        joined.update(block)
                        written += len(block)
            out.flush()
            os.fsync(out.fileno())
        if written != size or joined.hexdigest() != digest:
            raise Refusal(
                "REASSEMBLY_MISMATCH",
                f"the joined dataset does not have the size and the digest the manifest "
                f"records: {written} bytes, sha256 {joined.hexdigest()}",
            )
        os.replace(staging, draft)
    finally:
        if staging.exists():
            staging.unlink()

    return {
        "state": "restored",
        "action": "reassembled",
        "path": DRAFT.as_posix(),
        "size": size,
        "sha256": digest,
        "parts": [name for name, _, _ in parts],
        "note": "the parts were joined into the original dataset",
    }


def ensure_menu_draft(root: pathlib.Path = REPO) -> Dict[str, object]:
    """The menu dataset of the checkout, restored from its split parts.

    The rule is make-like: the target is produced when it is missing, and
    it is left alone when it is there.
    """
    return reassemble(root, check=False)


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=str(REPO),
                        help="the checkout the dataset belongs to")
    parser.add_argument("--check", action="store_true",
                        help="report what would happen and write nothing")
    arguments = parser.parse_args(argv)
    root = pathlib.Path(arguments.root).resolve()
    try:
        report = reassemble(root, check=arguments.check)
    except Refusal as refusal:
        print(json.dumps({"code": refusal.code, "note": refusal.detail},
                         ensure_ascii=False))
        return 2
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
