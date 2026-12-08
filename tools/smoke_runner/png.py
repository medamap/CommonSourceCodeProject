"""Minimal PNG decoder and exact region comparison.

The decoder supports the PNG forms the public screen observation produces:
8 bit depth, non-interlaced, colour types 0 (grey), 2 (RGB), 3 (palette),
4 (grey+alpha) and 6 (RGBA).  Chunk CRC values and the IEND terminator are
verified.  Pixels are returned as RGBA8 rows.
"""

from __future__ import annotations

import struct
import zlib
from dataclasses import dataclass
from typing import Dict, List, Optional, Tuple

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


class PngError(Exception):
    """Raised when a PNG file is malformed or uses an unsupported form."""


@dataclass
class DecodedImage:
    width: int
    height: int
    pixels: bytes

    def pixel(self, x: int, y: int) -> Tuple[int, int, int, int]:
        offset = (y * self.width + x) * 4
        return (
            self.pixels[offset],
            self.pixels[offset + 1],
            self.pixels[offset + 2],
            self.pixels[offset + 3],
        )


def _unfilter(raw: bytes, width: int, height: int, channels: int) -> bytes:
    stride = width * channels
    out = bytearray()
    pos = 0
    prev = bytearray(stride)
    for _ in range(height):
        if pos >= len(raw):
            raise PngError("truncated PNG image data")
        filter_type = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        if len(line) != stride:
            raise PngError("truncated PNG scanline")
        pos += stride
        if filter_type == 0:
            pass
        elif filter_type == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 0xFF
        elif filter_type == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif filter_type == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif filter_type == 4:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                up = prev[i]
                upleft = prev[i - channels] if i >= channels else 0
                p = left + up - upleft
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - upleft)
                if pa <= pb and pa <= pc:
                    pred = left
                elif pb <= pc:
                    pred = up
                else:
                    pred = upleft
                line[i] = (line[i] + pred) & 0xFF
        else:
            raise PngError(f"unsupported PNG filter type {filter_type}")
        out.extend(line)
        prev = line
    return bytes(out)


def decode_png(data: bytes) -> DecodedImage:
    """Decodes PNG bytes into RGBA8 pixels."""
    if not data.startswith(PNG_SIGNATURE):
        raise PngError("missing PNG signature")
    pos = len(PNG_SIGNATURE)
    header: Optional[Tuple[int, int, int, int, int, int, int]] = None
    idat = bytearray()
    palette = b""
    trns = b""
    seen_iend = False
    while pos + 8 <= len(data):
        length, chunk_type = struct.unpack(">I4s", data[pos:pos + 8])
        pos += 8
        body = data[pos:pos + length]
        if len(body) != length:
            raise PngError(f"truncated PNG chunk {chunk_type!r}")
        pos += length
        if pos + 4 > len(data):
            raise PngError("missing PNG chunk CRC")
        (crc,) = struct.unpack(">I", data[pos:pos + 4])
        pos += 4
        if zlib.crc32(chunk_type + body) & 0xFFFFFFFF != crc:
            raise PngError(f"PNG chunk CRC mismatch in {chunk_type!r}")
        if chunk_type == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif chunk_type == b"PLTE":
            palette = body
        elif chunk_type == b"tRNS":
            trns = body
        elif chunk_type == b"IDAT":
            idat.extend(body)
        elif chunk_type == b"IEND":
            seen_iend = True
            break
    if header is None:
        raise PngError("missing PNG IHDR")
    if not seen_iend:
        raise PngError("missing PNG IEND terminator")
    width, height, depth, colour, compression, filter_method, interlace = header
    if width == 0 or height == 0:
        raise PngError("PNG has zero dimension")
    if depth != 8:
        raise PngError(f"unsupported PNG bit depth {depth}")
    if compression != 0 or filter_method != 0:
        raise PngError("unsupported PNG compression or filter method")
    if interlace != 0:
        raise PngError("interlaced PNG is not supported")
    channels_map = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if colour not in channels_map:
        raise PngError(f"unsupported PNG colour type {colour}")
    channels = channels_map[colour]
    raw = zlib.decompress(bytes(idat))
    lines = _unfilter(raw, width, height, channels)
    pixels = bytearray()
    if colour == 3:
        if not palette:
            raise PngError("palette PNG without PLTE")
        for index in range(width * height):
            base = index * channels
            offset = lines[base] * 3
            if offset + 3 > len(palette):
                raise PngError("palette index out of range")
            r, g, b = palette[offset], palette[offset + 1], palette[offset + 2]
            a = trns[lines[base]] if lines[base] < len(trns) else 255
            pixels.extend((r, g, b, a))
    elif colour == 0:
        for index in range(width * height):
            value = lines[index]
            pixels.extend((value, value, value, 255))
    elif colour == 2:
        for index in range(width * height):
            base = index * 3
            pixels.extend((lines[base], lines[base + 1], lines[base + 2], 255))
    elif colour == 4:
        for index in range(width * height):
            base = index * 2
            value = lines[base]
            alpha = lines[base + 1]
            pixels.extend((value, value, value, alpha))
    else:
        for index in range(width * height):
            base = index * 4
            pixels.extend(lines[base:base + 4])
    return DecodedImage(width=width, height=height, pixels=bytes(pixels))


def decode_png_file(path: str) -> DecodedImage:
    with open(path, "rb") as handle:
        return decode_png(handle.read())


@dataclass
class RegionComparison:
    equal: bool
    diff_pixel_count: int
    max_channel_diff: int
    first_diff: Optional[Tuple[int, int]]
    rect: Tuple[int, int, int, int]
    expected_size: Tuple[int, int]
    actual_size: Tuple[int, int]

    def to_dict(self) -> Dict[str, object]:
        return {
            "equal": self.equal,
            "diff_pixel_count": self.diff_pixel_count,
            "max_channel_diff": self.max_channel_diff,
            "first_diff": list(self.first_diff) if self.first_diff else None,
            "rect": list(self.rect),
            "expected_size": list(self.expected_size),
            "actual_size": list(self.actual_size),
        }


def compare_regions(
    expected: DecodedImage,
    actual: DecodedImage,
    rect: Tuple[int, int, int, int],
    *,
    tolerance: int = 0,
) -> RegionComparison:
    """Compares the same rectangle of two images.

    Rectangles use the reduced image origin and are ``[x, y, width, height]``.
    The tolerance is the accepted difference of every channel of every pixel.
    """
    x, y, width, height = rect
    if width <= 0 or height <= 0:
        raise PngError("comparison rectangle must have positive size")
    for image in (expected, actual):
        if x < 0 or y < 0 or x + width > image.width or y + height > image.height:
            raise PngError("comparison rectangle is not contained in the image")
    diff_pixels = 0
    max_diff = 0
    first_diff: Optional[Tuple[int, int]] = None
    for row in range(y, y + height):
        for col in range(x, x + width):
            exp_px = expected.pixel(col, row)
            act_px = actual.pixel(col, row)
            diff = max(abs(exp_px[i] - act_px[i]) for i in range(4))
            if diff > max_diff:
                max_diff = diff
            if diff > tolerance:
                diff_pixels += 1
                if first_diff is None:
                    first_diff = (col, row)
    return RegionComparison(
        equal=diff_pixels == 0,
        diff_pixel_count=diff_pixels,
        max_channel_diff=max_diff,
        first_diff=first_diff,
        rect=(x, y, width, height),
        expected_size=(expected.width, expected.height),
        actual_size=(actual.width, actual.height),
    )
