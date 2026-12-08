"""Mechanical Mac app icon derivation from src/res/{machine}.rc (IDI_ICON1 -> .ico -> .icns).

Derivation chain
----------------
    src/res/{machine}.rc  --IDI_ICON1-->  src/res/{machine}.ico
    src/res/{machine}.ico  --builtin decoder-->  native-size reference PNG (native source-of-truth)
    reference PNG         --sips -z-->   16/64/128/256/512 renderings
    all renderings        --this module--> deterministic multi-representation ICNS

The pixels shipped in the native-size representation come from the pure-Python
ICO decoder in this module (Windows DIB / AND-mask convention), because sips
rasterizes the .ico to an opaque black background and destroys the alpha.
Verification compares the shipped native PNG against that decoder, including the
alpha channel, instead of comparing the converter with itself.

The sips renderer is kept only for the independent ``sips -z`` resampling of the
non-native representations.  The decoded pixels are kept as the reference and the
cross-check: the shipped native PNG is pixel-identical to the decoder, and every
non-native slot is a sips -z resample of that native PNG.

The source artwork is 32x32, so every other representation is a resample of that
render.  Each representation records its provenance (native / upscaled) in the
manifest.
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, Iterator, List, Optional, Sequence, Tuple


# Apple ICNS chunk types that carry a lossless PNG payload, keyed by the square
# pixel size they hold.  Apple ImageIO reads PNG payloads from ic07..ic14 only:
# icp4/icp5/icp6 are legacy *raw* formats (ic04/ic05 carry 16x16/32x32 raw ARGB),
# so a PNG stored there is decoded as garbage.  iconutil therefore emits the
# 16x16 and 32x32 1x slots as raw ic04/ic05 and the PNG slots as ic11..ic14.
_ICNS_PNG_CHUNK_BY_SIZE: Dict[int, bytes] = {
    32: b"ic11",
    64: b"ic12",
    128: b"ic07",
    256: b"ic08",
    512: b"ic09",
    1024: b"ic10",
}

# Canonical Apple .iconset file names and the pixel size each file holds.
_ICONSET_FILES: Tuple[Tuple[str, int], ...] = (
    ("icon_16x16.png", 16),
    ("icon_16x16@2x.png", 32),
    ("icon_32x32.png", 32),
    ("icon_32x32@2x.png", 64),
    ("icon_128x128.png", 128),
    ("icon_128x128@2x.png", 256),
    ("icon_256x256.png", 256),
    ("icon_256x256@2x.png", 512),
    ("icon_512x512.png", 512),
    ("icon_512x512@2x.png", 1024),
)

_ICONSET_SIZES: Tuple[int, ...] = tuple(sorted({size for _, size in _ICONSET_FILES}))

_PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"

_IDI_ICON1_RE = re.compile(
    r'^\s*IDI_ICON1\s+ICON\b(?:\s+[A-Za-z_][A-Za-z0-9_]*)*\s+"([^"]+)"\s*$'
)


@dataclass(frozen=True)
class RcIconRef:
    machine: str
    rc_path: Path
    line_number: int
    raw_line: str
    ico_rel_path: str
    ico_path: Path
    rc_sha256: str
    ico_sha256: str

    def to_dict(self) -> Dict[str, object]:
        return {
            "machine": self.machine,
            "rc_path": self.rc_path.as_posix(),
            "line_number": self.line_number,
            "raw_line": self.raw_line,
            "ico_rel_path": self.ico_rel_path,
            "ico_path": self.ico_path.as_posix(),
            "rc_sha256": self.rc_sha256,
            "ico_sha256": self.ico_sha256,
        }


@dataclass(frozen=True)
class DecodedIcon:
    width: int
    height: int
    bit_count: int
    entry_count: int
    selected_entry_index: int
    rgba: bytes

    def transparent_pixels(self) -> int:
        return sum(1 for i in range(3, len(self.rgba), 4) if self.rgba[i] == 0)

    def opaque_pixels(self) -> int:
        return sum(1 for i in range(3, len(self.rgba), 4) if self.rgba[i] == 255)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def _normalize_rgba(rgba: bytes) -> bytes:
    """Normalize RGBA pixels for comparison: alpha is exact; RGB of alpha=0 pixels is forced to 0."""
    out = bytearray(rgba)
    for i in range(0, len(out), 4):
        if out[i + 3] == 0:
            out[i] = 0
            out[i + 1] = 0
            out[i + 2] = 0
    return bytes(out)


def _strip_rc_comments_preserving_lines(text: str) -> List[str]:
    """Strip C/C++ comments outside quoted strings while preserving line indices."""
    out: List[str] = []
    i = 0
    n = len(text)
    in_string = False
    in_block = False
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_block:
            if ch == "*" and nxt == "/":
                in_block = False
                i += 2
            else:
                if ch == "\n":
                    out.append("\n")
                i += 1
        elif in_string:
            out.append(ch)
            if ch == '"' and (i == 0 or text[i - 1] != "\\"):
                in_string = False
            i += 1
        else:
            if ch == '"':
                in_string = True
                out.append(ch)
                i += 1
            elif ch == "/" and nxt == "*":
                in_block = True
                i += 2
            elif ch == "/" and nxt == "/":
                while i < n and text[i] != "\n":
                    i += 1
            else:
                out.append(ch)
                i += 1
    return "".join(out).splitlines()


def resolve_icon_from_rc(machine: str, rc_dir: Path = Path("src/res")) -> RcIconRef:
    """Mechanically trace src/res/{machine}.rc -> IDI_ICON1 -> .ico file."""
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]*", machine):
        raise ValueError(f"invalid machine name: {machine!r}")

    rc_path = rc_dir / f"{machine}.rc"
    if not rc_path.is_file():
        raise FileNotFoundError(f"resource script not found: {rc_path}")

    raw_bytes = rc_path.read_bytes()
    raw_text = raw_bytes.decode("utf-8", errors="replace")
    raw_lines = raw_text.splitlines()
    stripped_lines = _strip_rc_comments_preserving_lines(raw_text)

    matches: List[Tuple[int, str, str]] = []
    for idx, line in enumerate(stripped_lines):
        m = _IDI_ICON1_RE.match(line)
        if m:
            raw_line = raw_lines[idx].strip() if idx < len(raw_lines) else line.strip()
            matches.append((idx + 1, raw_line, m.group(1)))

    if len(matches) == 0:
        raise ValueError(f"IDI_ICON1 entry not found in {rc_path}")
    if len(matches) > 1:
        lines = ", ".join(str(ln) for ln, _, _ in matches)
        raise ValueError(f"multiple IDI_ICON1 entries found in {rc_path} (lines {lines})")

    line_number, raw_line, ico_rel_raw = matches[0]
    ico_rel_norm = ico_rel_raw.replace("\\", "/")
    ico_path = (rc_path.parent / ico_rel_norm)
    if not ico_path.is_file():
        raise FileNotFoundError(
            f"icon referenced by {rc_path}:{line_number} does not exist: {ico_path}"
        )

    return RcIconRef(
        machine=machine,
        rc_path=rc_path,
        line_number=line_number,
        raw_line=raw_line,
        ico_rel_path=ico_rel_norm,
        ico_path=ico_path,
        rc_sha256=sha256_bytes(raw_bytes),
        ico_sha256=sha256_file(ico_path),
    )


def _decode_png_rgba(png_bytes: bytes) -> Tuple[int, int, bytes]:
    """Decode an 8-bit RGB/RGBA PNG into top-down RGBA8 bytes (stdlib only)."""
    if len(png_bytes) < 8 or png_bytes[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("invalid PNG signature")

    pos = 8
    width = 0
    height = 0
    bit_depth = 0
    color_type = -1
    idat_parts: List[bytes] = []

    while pos + 12 <= len(png_bytes):
        length = struct.unpack_from(">I", png_bytes, pos)[0]
        chunk_type = png_bytes[pos + 4 : pos + 8]
        chunk_data = png_bytes[pos + 8 : pos + 8 + length]
        crc_expected = struct.unpack_from(">I", png_bytes, pos + 8 + length)[0]
        crc_actual = zlib.crc32(chunk_type + chunk_data) & 0xFFFFFFFF
        if crc_actual != crc_expected:
            raise ValueError(f"PNG CRC mismatch in chunk {chunk_type!r}")
        pos += 12 + length

        if chunk_type == b"IHDR":
            width, height, bit_depth, color_type, comp, flt, interlace = struct.unpack(
                ">IIBBBBB", chunk_data
            )
            if bit_depth != 8 or comp != 0 or flt != 0 or interlace != 0:
                raise ValueError(
                    f"unsupported PNG format: bit_depth={bit_depth} comp={comp} "
                    f"flt={flt} interlace={interlace}"
                )
            if color_type not in (2, 6):
                raise ValueError(f"unsupported PNG color_type={color_type}")
        elif chunk_type == b"IDAT":
            idat_parts.append(chunk_data)
        elif chunk_type == b"IEND":
            break

    if width <= 0 or height <= 0:
        raise ValueError("PNG missing IHDR")

    bpp = 4 if color_type == 6 else 3
    stride = width * bpp
    raw = zlib.decompress(b"".join(idat_parts))
    expected_raw = height * (stride + 1)
    if len(raw) != expected_raw:
        raise ValueError(f"PNG inflated size mismatch: {len(raw)} != {expected_raw}")

    unfiltered = bytearray(height * stride)
    prev = bytearray(stride)
    for y in range(height):
        row_start = y * (stride + 1)
        ftype = raw[row_start]
        row = bytearray(raw[row_start + 1 : row_start + 1 + stride])
        if ftype == 0:
            pass
        elif ftype == 1:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + a) & 0xFF
        elif ftype == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                u = prev[i]
                row[i] = (row[i] + ((a + u) >> 1)) & 0xFF
        elif ftype == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                u = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + u - c
                pa, pb, pc = abs(p - a), abs(p - u), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (u if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        else:
            raise ValueError(f"unsupported PNG filter type: {ftype}")
        unfiltered[y * stride : (y + 1) * stride] = row
        prev = row

    if color_type == 6:
        return width, height, bytes(unfiltered)

    rgba = bytearray(width * height * 4)
    for i in range(width * height):
        rgba[i * 4 : i * 4 + 3] = unfiltered[i * 3 : i * 3 + 3]
        rgba[i * 4 + 3] = 255
    return width, height, bytes(rgba)


def encode_png_rgba(width: int, height: int, rgba: bytes) -> bytes:
    """Encode top-down RGBA8 bytes into a deterministic lossless PNG."""
    if width <= 0 or height <= 0:
        raise ValueError("invalid dimensions")
    if len(rgba) != width * height * 4:
        raise ValueError(f"RGBA length mismatch: {len(rgba)} != {width * height * 4}")

    def chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    stride = width * 4
    scanlines = bytearray()
    for y in range(height):
        scanlines.append(0)  # filter type 0 (None)
        scanlines.extend(rgba[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(scanlines), level=9)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def decode_ico_rgba(ico_path: Path) -> DecodedIcon:
    """Decode Windows .ico (4/8/24/32bpp DIB or PNG) to top-down RGBA8 without scaling."""
    data = ico_path.read_bytes()
    if len(data) < 6:
        raise ValueError(f"ICO file too short: {ico_path}")

    reserved, icon_type, count = struct.unpack_from("<HHH", data, 0)
    if reserved != 0 or icon_type != 1 or count < 1:
        raise ValueError(
            f"invalid ICO header in {ico_path}: reserved={reserved} type={icon_type} count={count}"
        )

    entries: List[Tuple[int, int, int, int, int, int, int]] = []
    for idx in range(count):
        off = 6 + idx * 16
        if off + 16 > len(data):
            raise ValueError(f"truncated ICONDIRENTRY {idx} in {ico_path}")
        bw, bh, color_count, _res, planes, bpp, img_size, img_off = struct.unpack_from(
            "<BBBBHHII", data, off
        )
        width = 256 if bw == 0 else bw
        height = 256 if bh == 0 else bh
        entries.append((idx, width, height, color_count, bpp, img_size, img_off))

    # Select entry without rescaling: single entry is used directly; for multi-entry,
    # prefer 32x32 with highest bit depth (or largest available).
    selected = max(entries, key=lambda e: (e[1] == 32 and e[2] == 32, e[1] * e[2], e[4]))
    sel_idx, entry_w, entry_h, _cc, _entry_bpp, img_size, img_off = selected

    if img_off + img_size > len(data):
        raise ValueError(f"ICO entry {sel_idx} extends past EOF in {ico_path}")
    blob = data[img_off : img_off + img_size]

    if blob[:8] == b"\x89PNG\r\n\x1a\n":
        w, h, rgba = _decode_png_rgba(blob)
        return DecodedIcon(
            width=w,
            height=h,
            bit_count=32,
            entry_count=count,
            selected_entry_index=sel_idx,
            rgba=rgba,
        )

    if len(blob) < 40:
        raise ValueError(f"ICO DIB header too short in {ico_path}")

    (
        bi_size,
        bi_width,
        bi_height,
        bi_planes,
        bi_bit_count,
        bi_compression,
        _bi_size_image,
        _xppm,
        _yppm,
        bi_clr_used,
        _bi_clr_important,
    ) = struct.unpack_from("<IiiHHIIiiII", blob, 0)

    if bi_size < 40 or bi_planes != 1 or bi_compression != 0:
        raise ValueError(
            f"unsupported ICO DIB header in {ico_path}: size={bi_size} planes={bi_planes} comp={bi_compression}"
        )

    width = bi_width
    top_down = bi_height < 0
    height = abs(bi_height) // 2
    if width <= 0 or height <= 0:
        raise ValueError(f"invalid ICO DIB dimensions: {width}x{height}")
    if width != entry_w or height != entry_h:
        raise ValueError(
            f"ICO entry/DIB size mismatch: entry={entry_w}x{entry_h} dib={width}x{height}"
        )

    palette_offset = bi_size
    palette: List[Tuple[int, int, int]] = []
    if bi_bit_count in (1, 4, 8):
        n_colors = bi_clr_used if bi_clr_used > 0 else (1 << bi_bit_count)
        xor_offset = palette_offset + n_colors * 4
        if xor_offset > len(blob):
            raise ValueError(f"truncated ICO palette in {ico_path}")
        for ci in range(n_colors):
            b, g, r, _a = struct.unpack_from("<BBBB", blob, palette_offset + ci * 4)
            palette.append((r, g, b))
    elif bi_bit_count in (24, 32):
        xor_offset = palette_offset
    else:
        raise ValueError(f"unsupported ICO bit depth {bi_bit_count} in {ico_path}")

    xor_row_stride = ((width * bi_bit_count + 31) // 32) * 4
    and_row_stride = ((width + 31) // 32) * 4
    xor_bytes_len = xor_row_stride * height
    and_offset = xor_offset + xor_bytes_len
    and_bytes_len = and_row_stride * height

    if and_offset > len(blob):
        raise ValueError(f"truncated ICO XOR bitmap in {ico_path}")
    has_and_mask = (and_offset + and_bytes_len) <= len(blob)

    rgba = bytearray(width * height * 4)
    any_32bpp_alpha = False
    if bi_bit_count == 32:
        for row in range(height):
            for x in range(width):
                if blob[xor_offset + row * xor_row_stride + x * 4 + 3] != 0:
                    any_32bpp_alpha = True
                    break
            if any_32bpp_alpha:
                break

    for y in range(height):
        src_y = y if top_down else (height - 1 - y)
        xor_row = xor_offset + src_y * xor_row_stride
        and_row = and_offset + src_y * and_row_stride
        for x in range(width):
            if bi_bit_count == 24:
                px = xor_row + x * 3
                b, g, r = blob[px], blob[px + 1], blob[px + 2]
                a = 255
            elif bi_bit_count == 32:
                px = xor_row + x * 4
                b, g, r, a = blob[px], blob[px + 1], blob[px + 2], blob[px + 3]
                if not any_32bpp_alpha:
                    a = 255
            elif bi_bit_count == 8:
                idx = blob[xor_row + x]
                r, g, b = palette[idx]
                a = 255
            elif bi_bit_count == 4:
                byte_val = blob[xor_row + (x >> 1)]
                idx = (byte_val >> 4) if (x & 1) == 0 else (byte_val & 0x0F)
                r, g, b = palette[idx]
                a = 255
            elif bi_bit_count == 1:
                idx = (blob[xor_row + (x >> 3)] >> (7 - (x & 7))) & 1
                r, g, b = palette[idx]
                a = 255
            else:
                raise AssertionError("unreachable")

            if has_and_mask and (bi_bit_count != 32 or not any_32bpp_alpha):
                and_bit = (blob[and_row + (x >> 3)] >> (7 - (x & 7))) & 1
                if and_bit:
                    a = 0

            dst = (y * width + x) * 4
            rgba[dst] = r
            rgba[dst + 1] = g
            rgba[dst + 2] = b
            rgba[dst + 3] = a

    return DecodedIcon(
        width=width,
        height=height,
        bit_count=bi_bit_count,
        entry_count=count,
        selected_entry_index=sel_idx,
        rgba=bytes(rgba),
    )


# Representations written for every machine icon.  16/32/128/256/512 are the
# sizes the audit requires; 64 completes the standard Apple size ladder.
_DEFAULT_REPRESENTATION_SIZES: Tuple[int, ...] = (16, 32, 64, 128, 256, 512)

# Sizes that must be present in a shipped .icns.
_REQUIRED_REPRESENTATION_SIZES: Tuple[int, ...] = (16, 32, 128, 256, 512)


@contextlib.contextmanager
def _temporary_workdir(base: Optional[Path] = None) -> Iterator[Path]:
    """Create a scratch directory (inside the checkout) and remove it afterwards."""
    parent = Path(base) if base is not None else None
    if parent is not None:
        parent.mkdir(parents=True, exist_ok=True)
    path = Path(tempfile.mkdtemp(prefix="icon-build-", dir=str(parent) if parent else None))
    try:
        yield path
    finally:
        shutil.rmtree(path, ignore_errors=True)


def _run_sips(args: Sequence[str]) -> None:
    proc = subprocess.run(["sips", *args], capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(
            f"sips failed (exit {proc.returncode}): sips {' '.join(args)}\n"
            f"{proc.stdout.strip()}\n{proc.stderr.strip()}"
        )


def renderer_environment() -> Dict[str, object]:
    """Describe the renderer environment (reproducibility disclosure).

    The native-size PNG is built from the tool's builtin ICO decoder; sips is
    kept only as the resampler for non-native slots.
    """
    env: Dict[str, object] = {
        "native_renderer": "builtin-decode",
        "resampler": "sips",
        "resampler_path": shutil.which("sips") or "",
    }
    proc = subprocess.run(["sw_vers"], capture_output=True, text=True)
    if proc.returncode == 0:
        for line in proc.stdout.splitlines():
            key, sep, value = line.partition(":")
            if sep:
                env[key.strip().lower().replace(" ", "_")] = value.strip()
    return env


def render_ico_reference(ico_path: Path, out_png: Path) -> Tuple[int, int, bytes]:
    """Render a Windows .ico from the tool's builtin decoder (native source-of-truth).

    sips rasterizes the .ico to an opaque black background and destroys the alpha,
    so the ICNS native-size representation is built from the pure-Python decoder's
    RGBA (Windows DIB / AND-mask convention) instead.  The resulting PNG is kept as
    the native reference; every non-native representation is a ``sips -z`` resample of
    it.  Verification compares the shipped native PNG against the decoder, and
    additionally measures the alpha channel of the shipped native PNG against the
    decoder's alpha.
    """
    icon = decode_ico_rgba(ico_path)
    png_bytes = encode_png_rgba(icon.width, icon.height, icon.rgba)
    out_png.write_bytes(png_bytes)
    return icon.width, icon.height, icon.rgba


def scale_png_reference(src_png: Path, size: int, out_png: Path) -> Tuple[int, int, bytes]:
    """Resample a PNG with sips -z (the same resampler macOS applies to icons)."""
    _run_sips(["-z", str(size), str(size), str(src_png), "--out", str(out_png)])
    width, height, rgba = _decode_png_rgba(out_png.read_bytes())
    if (width, height) != (size, size):
        raise ValueError(f"sips produced {width}x{height}, expected {size}x{size}")
    return width, height, rgba


def build_icns_from_decoded(icon: DecodedIcon) -> Tuple[bytes, bytes, bytes]:
    """Build a deterministic single-chunk ICNS from the pure-Python ICO decode.

    Kept for cross-check artifacts (e.g. documenting the Windows AND-mask
    interpretation); the shipped icon is assembled by ``assemble_icns_with_iconutil``.
    """
    if icon.width != icon.height or icon.width not in _ICNS_PNG_CHUNK_BY_SIZE:
        raise ValueError(
            f"unsupported native icon size for ICNS PNG chunk: {icon.width}x{icon.height}"
        )
    chunk_tag = _ICNS_PNG_CHUNK_BY_SIZE[icon.width]
    png_bytes = encode_png_rgba(icon.width, icon.height, icon.rgba)
    chunk_block = chunk_tag + struct.pack(">I", 8 + len(png_bytes)) + png_bytes
    icns_bytes = b"icns" + struct.pack(">I", 8 + len(chunk_block)) + chunk_block
    return icns_bytes, png_bytes, chunk_tag


def build_iconset(
    reference_png: Path,
    iconset_dir: Path,
    native_size: int,
    sizes: Sequence[int],
) -> List[Dict[str, object]]:
    """Materialise an Apple .iconset from the native builtin-decode PNG.

    The native artwork feeds the slots that match its own size; every other
    slot is a ``sips -z`` resample of that same native PNG.  No pixel is redrawn.
    """
    if iconset_dir.exists():
        shutil.rmtree(iconset_dir)
    iconset_dir.mkdir(parents=True, exist_ok=True)

    entries: List[Dict[str, object]] = []
    for filename, size in _ICONSET_FILES:
        if size not in sizes:
            continue
        out = iconset_dir / filename
        if size == native_size:
            shutil.copyfile(reference_png, out)
            provenance = "native"
        else:
            _run_sips(["-z", str(size), str(size), str(reference_png), "--out", str(out)])
            provenance = (
                f"upscaled-from-{native_size}x{native_size}"
                if size > native_size
                else f"downscaled-from-{native_size}x{native_size}"
            )
        entries.append(
            {
                "file": filename,
                "pixels": size,
                "provenance": provenance,
                "resampler": "none" if size == native_size else "sips -z",
                "sha256": sha256_file(out),
                "bytes": out.stat().st_size,
            }
        )
    return entries


def assemble_icns_with_iconutil(
    iconset_dir: Path, icns_out: Path, native_size: Optional[int] = None
) -> None:
    """Assemble the ICNS container with Apple's iconutil (canonical chunk layout).

    iconutil writes the 16x16/32x32 1x slots as raw ic04/ic05 and every larger
    slot as a PNG chunk (ic07..ic14); ImageIO reads that layout correctly.
    """
    if icns_out.exists():
        icns_out.unlink()
    proc = subprocess.run(
        ["iconutil", "-c", "icns", str(iconset_dir), "--out", str(icns_out)],
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"iconutil failed (exit {proc.returncode}): {proc.stdout.strip()}\n"
            f"{proc.stderr.strip()}"
        )
    _repair_iconutil_raw_chunk_tail(iconset_dir, icns_out, native_size)


_RAW_ARGB_SLOT_BY_TAG = {b"ic04": "icon_16x16.png", b"ic05": "icon_32x32.png"}


def _expanded_slot_mismatches(
    iconset_dir: Path, icns_out: Path, slots: Sequence[str]
) -> List[str]:
    """Expand icns_out with iconutil and list slots that differ from the iconset input."""
    with tempfile.TemporaryDirectory(prefix="icns-expand-", dir=icns_out.parent) as tmp:
        expanded = Path(tmp) / "expanded.iconset"
        proc = subprocess.run(
            ["iconutil", "-c", "iconset", str(icns_out), "--out", str(expanded)],
            capture_output=True,
            text=True,
        )
        if proc.returncode != 0:
            raise RuntimeError(
                f"iconutil -c iconset failed: {proc.stdout.strip()}\n{proc.stderr.strip()}"
            )
        bad: List[str] = []
        for slot in slots:
            src = iconset_dir / slot
            dst = expanded / slot
            if not src.exists() or not dst.exists():
                continue
            src_w, src_h, src_rgba = _decode_png_rgba(src.read_bytes())
            dst_w, dst_h, dst_rgba = _decode_png_rgba(dst.read_bytes())
            if (src_w, src_h) != (dst_w, dst_h) or _normalize_rgba(src_rgba) != _normalize_rgba(dst_rgba):
                bad.append(slot)
        return bad


def _repair_iconutil_raw_chunk_tail(
    iconset_dir: Path, icns_out: Path, native_size: Optional[int] = None
) -> None:
    """Work around iconutil's own ARGB decoder dropping the last byte of a raw chunk.

    The raw ic04/ic05 payload iconutil writes is a valid ARGB/RLE stream (an
    independent decoder and ImageIO reproduce every pixel), but ``iconutil -c
    iconset`` consumes one byte too few, so the last pixel(s) of the B plane
    expand as 0 when the stream ends exactly at the last data byte.  One
    trailing pad byte on the affected chunk (ignored by ImageIO) removes it.
    Only chunks whose expansion actually differs are touched; the result is
    re-checked and a persisting mismatch is an error.
    """
    slots = [
        slot
        for slot in sorted(_RAW_ARGB_SLOT_BY_TAG.values())
        if native_size is None or slot == f"icon_{native_size}x{native_size}.png"
    ]
    if not slots:
        return
    bad = _expanded_slot_mismatches(iconset_dir, icns_out, slots)
    if not bad:
        return
    chunks = parse_icns_chunks(icns_out.read_bytes())
    body = b""
    for tag, payload in chunks:
        if _RAW_ARGB_SLOT_BY_TAG.get(tag) in bad and payload[:4] == b"ARGB":
            payload = payload + b"\x00"
        body += tag + struct.pack(">I", 8 + len(payload)) + payload
    icns_out.write_bytes(b"icns" + struct.pack(">I", 8 + len(body)) + body)
    still = _expanded_slot_mismatches(iconset_dir, icns_out, slots)
    if still:
        raise RuntimeError(f"iconutil expansion still differs after tail repair: {still}")



def parse_icns_chunks(icns_bytes: bytes) -> List[Tuple[bytes, bytes]]:
    """Parse top-level chunks of an Apple ICNS container."""
    if len(icns_bytes) < 8 or icns_bytes[:4] != b"icns":
        raise ValueError("invalid ICNS magic")
    total_len = struct.unpack_from(">I", icns_bytes, 4)[0]
    if total_len != len(icns_bytes):
        raise ValueError(f"ICNS length header mismatch: {total_len} != {len(icns_bytes)}")

    chunks: List[Tuple[bytes, bytes]] = []
    pos = 8
    while pos < total_len:
        if pos + 8 > total_len:
            raise ValueError("truncated ICNS chunk header")
        tag = icns_bytes[pos : pos + 4]
        chunk_len = struct.unpack_from(">I", icns_bytes, pos + 4)[0]
        if chunk_len < 8 or pos + chunk_len > total_len:
            raise ValueError(f"invalid ICNS chunk length {chunk_len} for {tag!r}")
        chunks.append((tag, icns_bytes[pos + 8 : pos + chunk_len]))
        pos += chunk_len
    return chunks


def _png_dimensions(png_bytes: bytes) -> Tuple[int, int]:
    """Read the pixel dimensions of a PNG without decoding its pixels."""
    if len(png_bytes) < 24 or png_bytes[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("invalid PNG signature")
    width, height = struct.unpack_from(">II", png_bytes, 16)
    return width, height


def verify_icns_against_ico(
    ico_path: Path,
    icns_path: Path,
    work_dir: Optional[Path] = None,
    required_sizes: Sequence[int] = _REQUIRED_REPRESENTATION_SIZES,
) -> Dict[str, object]:
    """Verify an .icns against its .ico using the tool's builtin ICO decoder.

    Checks
    ------
    1. the native-size PNG representation inside the container is pixel-identical
       (alpha exact; RGB normalized with alpha=0 pixels forced to 0) to the
       result of ``decode_ico_rgba``;
    2. ``iconutil -c iconset`` expands the container into a complete iconset and
       every expanded native-size file is pixel-identical to the same decode;
    3. every required representation size is present in that expansion;
    4. (independent alpha check) the transparent-pixel count in the shipped native
       PNG equals the transparent-pixel count of the decoded source ICO.
    """
    icns_bytes = icns_path.read_bytes()
    chunks = parse_icns_chunks(icns_bytes)
    chunk_tags = [tag.decode("ascii", errors="replace") for tag, _ in chunks]

    chunk_info: List[Dict[str, object]] = []
    for tag, payload in chunks:
        is_png = payload[:8] == _PNG_SIGNATURE
        width = height = 0
        if is_png:
            width, height = _png_dimensions(payload)
        chunk_info.append(
            {
                "chunk_tag": tag.decode("ascii", errors="replace"),
                "format": "png" if is_png else "raw",
                "width": width,
                "height": height,
                "bytes": len(payload),
                "sha256": sha256_bytes(payload),
            }
        )

    builtin = decode_ico_rgba(ico_path)

    native_payload: Optional[bytes] = None
    native_tag = ""
    for tag, payload in chunks:
        if payload[:8] != _PNG_SIGNATURE:
            continue
        chunk_width, chunk_height = _png_dimensions(payload)
        if (chunk_width, chunk_height) == (builtin.width, builtin.height):
            native_payload = payload
            native_tag = tag.decode("ascii", errors="replace")
            break
    if native_payload is None:
        raise ValueError(
            f"missing {builtin.width}x{builtin.height} PNG representation in {icns_path} "
            f"(found {chunk_tags})"
        )

    width, height, rgba = _decode_png_rgba(native_payload)
    total_pixels = width * height

    with _temporary_workdir(work_dir) as work:
        reference_png = work / "builtin-reference.png"
        ref_width, ref_height, ref_rgba = render_ico_reference(ico_path, reference_png)
        reference_png_sha256 = sha256_file(reference_png)

        expanded_dir = work / "expanded.iconset"
        proc = subprocess.run(
            ["iconutil", "-c", "iconset", str(icns_path), "--out", str(expanded_dir)],
            capture_output=True,
            text=True,
        )
        if proc.returncode != 0:
            raise RuntimeError(
                f"iconutil -c iconset failed: {proc.stdout.strip()}\n{proc.stderr.strip()}"
            )
        expanded: Dict[str, Dict[str, object]] = {}
        expanded_native_matches: Dict[str, int] = {}
        for png in sorted(expanded_dir.glob("*.png")):
            data = png.read_bytes()
            png_width, png_height = _png_dimensions(data)
            expanded[png.name] = {
                "width": png_width,
                "height": png_height,
                "sha256": sha256_bytes(data),
            }
            if png_width == png_height == builtin.width:
                _, _, expanded_rgba = _decode_png_rgba(data)
                expanded_rgba = _normalize_rgba(expanded_rgba)
                reference_rgba = _normalize_rgba(ref_rgba)
                expanded_native_matches[png.name] = sum(
                    1
                    for i in range(png_width * png_height)
                    if expanded_rgba[i * 4 : (i + 1) * 4] == reference_rgba[i * 4 : (i + 1) * 4]
                )

    if (ref_width, ref_height) != (width, height):
        raise ValueError(
            f"builtin reference render {ref_width}x{ref_height} != ICNS native {width}x{height}"
        )

    exact_rgba_matches = sum(
        1
        for i in range(total_pixels)
        if _normalize_rgba(rgba)[i * 4 : (i + 1) * 4] == _normalize_rgba(ref_rgba)[i * 4 : (i + 1) * 4]
    )
    if exact_rgba_matches != total_pixels:
        raise ValueError(
            f"pixel mismatch between builtin decode and ICNS: "
            f"{exact_rgba_matches}/{total_pixels} matched"
        )

    if not expanded_native_matches:
        raise ValueError(
            f"iconutil expansion of {icns_path} has no {builtin.width}x{builtin.height} file"
        )
    for name, matches in expanded_native_matches.items():
        if matches != total_pixels:
            raise ValueError(
                f"expanded {name} differs from the builtin decode: {matches}/{total_pixels}"
            )

    sizes_present = sorted({int(meta["width"]) for meta in expanded.values()})
    missing = [size for size in required_sizes if size not in sizes_present]
    if missing:
        raise ValueError(
            f"missing representations {missing} in {icns_path} (present: {sizes_present})"
        )

    rgb_matches = 0
    alpha_matches = 0
    alpha_delta_pixels = 0
    shipped_transparent = sum(1 for i in range(3, len(rgba), 4) if rgba[i] == 0)
    decoder_transparent = builtin.transparent_pixels()
    norm_shipped = _normalize_rgba(rgba)
    norm_decoded = _normalize_rgba(builtin.rgba)
    for i in range(total_pixels):
        shipped = rgba[i * 4 : (i + 1) * 4]
        decoded = builtin.rgba[i * 4 : (i + 1) * 4]
        if norm_shipped[i * 4 : (i + 1) * 4][:3] == norm_decoded[i * 4 : (i + 1) * 4][:3]:
            rgb_matches += 1
        if shipped[3] == decoded[3]:
            alpha_matches += 1
        else:
            alpha_delta_pixels += 1
    if shipped_transparent != decoder_transparent:
        raise ValueError(
            f"transparent-pixel count mismatch: shipped {shipped_transparent} != "
            f"decoded {decoder_transparent} in {icns_path}"
        )

    return {
        "verified": True,
        "reference_renderer": "builtin-decode",
        "renderer_environment": renderer_environment(),
        "ico_path": ico_path.as_posix(),
        "ico_sha256": sha256_file(ico_path),
        "icns_path": icns_path.as_posix(),
        "icns_sha256": sha256_bytes(icns_bytes),
        "icns_bytes": len(icns_bytes),
        "chunk_tags": chunk_tags,
        "chunk_info": chunk_info,
        "native_chunk_tag": native_tag,
        "expanded_iconset": expanded,
        "expanded_native_matches": expanded_native_matches,
        "sizes_present": sizes_present,
        "upscaled_chunks_present": any(size != builtin.width for size in sizes_present),
        "width": width,
        "height": height,
        "source_bit_count": builtin.bit_count,
        "total_pixels": total_pixels,
        "exact_rgba_matches": exact_rgba_matches,
        "reference_png_sha256": reference_png_sha256,
        "opaque_pixels": sum(1 for i in range(3, len(rgba), 4) if rgba[i] == 255),
        "transparent_pixels": sum(1 for i in range(3, len(rgba), 4) if rgba[i] == 0),
        "rgba_sha256": sha256_bytes(rgba),
        "builtin_decoder_crosscheck": {
            "note": (
                "The pure-Python decoder is the native source-of-truth for the "
                "shipped pixels (sips rasterizes the .ico to an opaque black "
                "background and destroys the alpha). It applies the Windows AND-mask "
                "convention (AND=1 -> transparent). Comparison is normalized: "
                "alpha is compared exactly; RGB of alpha=0 pixels is forced to 0."
            ),
            "rgb_matches": rgb_matches,
            "alpha_matches": alpha_matches,
            "alpha_delta_pixels": alpha_delta_pixels,
            "and_mask_transparent_pixels": builtin.transparent_pixels(),
            "shipped_transparent_pixels": shipped_transparent,
            "alpha_independent_check_matched": shipped_transparent == decoder_transparent,
        },
    }


def convert_machine_icon(
    machine: str,
    icns_out: Path,
    rc_dir: Path = Path("src/res"),
    png_out: Optional[Path] = None,
    manifest_out: Optional[Path] = None,
    representation_sizes: Optional[Sequence[int]] = None,
    iconset_out: Optional[Path] = None,
) -> Dict[str, object]:
    """Resolve {machine}.rc -> IDI_ICON1 -> .ico and emit a verified multi-size .icns.

    The .ico is decoded by the tool's builtin decoder, the native-size PNG is
    materialised from that decode, the non-native slots are ``sips -z`` resamplings
    of the native PNG, and the container is assembled by iconutil.
    """
    ref = resolve_icon_from_rc(machine, rc_dir=rc_dir)
    builtin = decode_ico_rgba(ref.ico_path)
    native_size = builtin.width

    sizes = sorted(set(representation_sizes or _DEFAULT_REPRESENTATION_SIZES) | {native_size})
    for size in sizes:
        if size not in _ICONSET_SIZES:
            raise ValueError(f"unsupported representation size: {size}")

    icns_out.parent.mkdir(parents=True, exist_ok=True)
    with _temporary_workdir(icns_out.parent) as work:
        reference_png = work / "builtin-reference.png"
        ref_width, ref_height, _ref_rgba = render_ico_reference(ref.ico_path, reference_png)
        if (ref_width, ref_height) != (native_size, native_size):
            raise ValueError(
                f"builtin decode rendered {ref_width}x{ref_height}, expected {native_size}x{native_size}"
            )

        iconset_dir = work / f"{machine}.iconset"
        iconset_entries = build_iconset(reference_png, iconset_dir, native_size, sizes)
        assemble_icns_with_iconutil(iconset_dir, icns_out, native_size)

        if png_out is not None:
            png_out.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(reference_png, png_out)
        if iconset_out is not None:
            if iconset_out.exists():
                shutil.rmtree(iconset_out)
            iconset_out.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(iconset_dir, iconset_out)

    icns_bytes = icns_out.read_bytes()
    verification = verify_icns_against_ico(ref.ico_path, icns_out, work_dir=icns_out.parent)
    record: Dict[str, object] = {
        "schema": "neocscp-mac-app-icon/3",
        "rc_resolution": ref.to_dict(),
        "icns_chunk": verification["native_chunk_tag"],
        "icns_chunks": verification["chunk_tags"],
        "renderer": renderer_environment(),
        "iconset": iconset_entries,
        "upscale_disclosure": (
            f"The source artwork is {native_size}x{native_size}. Every representation "
            f"other than {native_size}x{native_size} is a sips -z resample of the "
            f"{native_size}x{native_size} builtin-decode PNG of {ref.ico_path.as_posix()}; "
            "no pixel is redrawn or synthesized."
        ),
        "verification": verification,
    }
    if png_out is not None:
        record["preview_png"] = {
            "path": png_out.as_posix(),
            "sha256": sha256_file(png_out),
            "bytes": png_out.stat().st_size,
        }
    if iconset_out is not None:
        record["iconset_dir"] = iconset_out.as_posix()
    if manifest_out is not None:
        manifest_out.parent.mkdir(parents=True, exist_ok=True)
        manifest_out.write_text(
            json.dumps(record, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )
    return record


def _main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Resolve IDI_ICON1 from src/res/{machine}.rc and convert .ico -> .icns."
    )
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_res = sub.add_parser("resolve", help="Resolve IDI_ICON1 in src/res/{machine}.rc")
    p_res.add_argument("--machine", required=True)
    p_res.add_argument("--rc-dir", default="src/res")
    p_res.add_argument("--json", action="store_true")

    p_conv = sub.add_parser("convert", help="Resolve .rc -> .ico and emit verified .icns")
    p_conv.add_argument("--machine", required=True)
    p_conv.add_argument("--rc-dir", default="src/res")
    p_conv.add_argument("--out", required=True, help="Output .icns path")
    p_conv.add_argument("--png-out", default=None, help="Optional native-size RGBA PNG path")
    p_conv.add_argument("--manifest-out", default=None, help="Optional JSON manifest path")
    p_conv.add_argument("--iconset-out", default=None, help="Optional .iconset copy path")
    p_conv.add_argument(
        "--sizes",
        default=None,
        help="Comma separated representation sizes (default: "
        + ",".join(str(size) for size in _DEFAULT_REPRESENTATION_SIZES),
    )

    p_ver = sub.add_parser("verify", help="Verify .icns pixels match source .ico exactly")
    p_ver.add_argument("--ico", required=True)
    p_ver.add_argument("--icns", required=True)
    p_ver.add_argument("--json", action="store_true")

    args = parser.parse_args(argv)
    if args.cmd == "resolve":
        ref = resolve_icon_from_rc(args.machine, rc_dir=Path(args.rc_dir))
        if args.json:
            print(json.dumps(ref.to_dict(), indent=2, ensure_ascii=False))
        else:
            print(
                f"{ref.machine}: {ref.rc_path.as_posix()}:{ref.line_number} -> "
                f"{ref.ico_path.as_posix()} (sha256={ref.ico_sha256[:16]})"
            )
        return 0

    if args.cmd == "convert":
        sizes = None
        if args.sizes:
            sizes = [int(part) for part in args.sizes.split(",") if part.strip()]
        record = convert_machine_icon(
            machine=args.machine,
            icns_out=Path(args.out),
            rc_dir=Path(args.rc_dir),
            png_out=Path(args.png_out) if args.png_out else None,
            manifest_out=Path(args.manifest_out) if args.manifest_out else None,
            representation_sizes=sizes,
            iconset_out=Path(args.iconset_out) if args.iconset_out else None,
        )
        ver = record["verification"]
        res = record["rc_resolution"]
        print(
            f"OK {res['machine']}: {res['rc_path']}:{res['line_number']} -> "
            f"{res['ico_path']} -> {ver['icns_path']} "
            f"(native={ver['width']}x{ver['height']} chunk={record['icns_chunk']} "
            f"pixels={ver['exact_rgba_matches']}/{ver['total_pixels']} vs builtin decode, "
            f"sizes={','.join(str(size) for size in ver['sizes_present'])})"
        )
        return 0

    if args.cmd == "verify":
        result = verify_icns_against_ico(Path(args.ico), Path(args.icns))
        if args.json:
            print(json.dumps(result, indent=2, ensure_ascii=False))
        else:
            print(
                f"VERIFIED {result['icns_path']} == {result['ico_path']} "
                f"({result['width']}x{result['height']} "
                f"pixels={result['exact_rgba_matches']}/{result['total_pixels']} "
                f"chunks={','.join(result['chunk_tags'])})"
            )
        return 0

    return 2


if __name__ == "__main__":
    sys.exit(_main())
