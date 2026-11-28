"""Mechanical Mac app icon derivation from src/res/{machine}.rc (IDI_ICON1 -> .ico -> .icns).

Derives the application icon strictly by parsing IDI_ICON1 in the target
machine's Windows resource script (.rc), decodes the original 32x32 .ico pixels
faithfully without upscaling or redrawing, writes a deterministic Apple ICNS
container holding only the original 32x32 image (icp5 PNG chunk), and provides
pixel-exact verification against the source .ico.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple


# Apple ICNS chunk types for lossless PNG payloads keyed by square dimension.
_ICNS_PNG_CHUNK_BY_SIZE: Dict[int, bytes] = {
    16: b"icp4",
    32: b"icp5",
    64: b"icp6",
    128: b"ic07",
    256: b"ic08",
    512: b"ic09",
    1024: b"ic10",
}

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


def build_icns_from_decoded(icon: DecodedIcon) -> Tuple[bytes, bytes, bytes]:
    """Build a deterministic single-chunk ICNS holding only the native-size PNG.

    Returns (icns_bytes, png_bytes, chunk_tag). Never upscales or synthesizes sizes.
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


def verify_icns_against_ico(ico_path: Path, icns_path: Path) -> Dict[str, object]:
    """Independently verify that .icns contains the exact native .ico artwork."""
    src = decode_ico_rgba(ico_path)
    icns_bytes = icns_path.read_bytes()
    chunks = parse_icns_chunks(icns_bytes)
    expected_tag = _ICNS_PNG_CHUNK_BY_SIZE.get(src.width)
    if expected_tag is None:
        raise ValueError(f"unsupported source icon width: {src.width}")

    chunk_tags = [tag.decode("ascii", errors="replace") for tag, _ in chunks]
    if len(chunks) != 1 or chunks[0][0] != expected_tag:
        raise ValueError(
            f"expected sole native chunk {expected_tag.decode('ascii')}, found {chunk_tags}"
        )

    icns_w, icns_h, icns_rgba = _decode_png_rgba(chunks[0][1])
    if (icns_w, icns_h) != (src.width, src.height):
        raise ValueError(
            f"ICNS decoded size {icns_w}x{icns_h} != source ICO size {src.width}x{src.height}"
        )

    total_pixels = src.width * src.height
    exact_rgba_matches = sum(
        1
        for i in range(total_pixels)
        if icns_rgba[i * 4 : (i + 1) * 4] == src.rgba[i * 4 : (i + 1) * 4]
    )
    if exact_rgba_matches != total_pixels:
        raise ValueError(
            f"pixel mismatch between ICO and ICNS: {exact_rgba_matches}/{total_pixels} matched"
        )

    return {
        "verified": True,
        "ico_path": ico_path.as_posix(),
        "ico_sha256": sha256_file(ico_path),
        "icns_path": icns_path.as_posix(),
        "icns_sha256": sha256_bytes(icns_bytes),
        "icns_bytes": len(icns_bytes),
        "chunk_tags": chunk_tags,
        "upscaled_chunks_present": False,
        "width": src.width,
        "height": src.height,
        "source_bit_count": src.bit_count,
        "total_pixels": total_pixels,
        "exact_rgba_matches": exact_rgba_matches,
        "opaque_pixels": src.opaque_pixels(),
        "transparent_pixels": src.transparent_pixels(),
        "rgba_sha256": sha256_bytes(src.rgba),
    }


def convert_machine_icon(
    machine: str,
    icns_out: Path,
    rc_dir: Path = Path("src/res"),
    png_out: Optional[Path] = None,
    manifest_out: Optional[Path] = None,
) -> Dict[str, object]:
    """Resolve {machine}.rc -> IDI_ICON1 -> .ico and emit verified .icns."""
    ref = resolve_icon_from_rc(machine, rc_dir=rc_dir)
    decoded = decode_ico_rgba(ref.ico_path)
    icns_bytes, png_bytes, chunk_tag = build_icns_from_decoded(decoded)

    icns_out.parent.mkdir(parents=True, exist_ok=True)
    icns_out.write_bytes(icns_bytes)
    if png_out is not None:
        png_out.parent.mkdir(parents=True, exist_ok=True)
        png_out.write_bytes(png_bytes)

    verification = verify_icns_against_ico(ref.ico_path, icns_out)
    record: Dict[str, object] = {
        "schema": "neocscp-mac-app-icon/1",
        "rc_resolution": ref.to_dict(),
        "icns_chunk": chunk_tag.decode("ascii"),
        "verification": verification,
    }
    if png_out is not None:
        record["preview_png"] = {
            "path": png_out.as_posix(),
            "sha256": sha256_bytes(png_bytes),
            "bytes": len(png_bytes),
        }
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
    p_conv.add_argument("--png-out", default=None, help="Optional native 32x32 RGBA PNG path")
    p_conv.add_argument("--manifest-out", default=None, help="Optional JSON manifest path")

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
        record = convert_machine_icon(
            machine=args.machine,
            icns_out=Path(args.out),
            rc_dir=Path(args.rc_dir),
            png_out=Path(args.png_out) if args.png_out else None,
            manifest_out=Path(args.manifest_out) if args.manifest_out else None,
        )
        ver = record["verification"]
        res = record["rc_resolution"]
        print(
            f"OK {res['machine']}: {res['rc_path']}:{res['line_number']} -> "
            f"{res['ico_path']} -> {ver['icns_path']} "
            f"({ver['width']}x{ver['height']} chunk={record['icns_chunk']} "
            f"pixels={ver['exact_rgba_matches']}/{ver['total_pixels']})"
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
