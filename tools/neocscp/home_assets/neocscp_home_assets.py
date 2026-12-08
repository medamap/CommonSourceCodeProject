#!/usr/bin/env python3
# neocscp_home_assets.py -- fetch and generate the files an X1 home needs.
#
# Fills in ONLY what is missing in a NeoCSCP home folder:
#   <home>/CommonSourceCodeProject/
#     IPLROM.X1 / IPLROM.X1T   meister68k X1_compatible_rom (GitHub release)
#     FNT0808.X1               meister68k X1_compatible_font (GitHub release)
#     CGROM.X1                 same bytes as FNT0808.X1 (measured identical)
#     FNT0816.X1               generated from DotGothic16 (Google Fonts, OFL)
#     FNT1616.X1               generated from DotGothic16 (Google Fonts, OFL)
#     PCG0808.X1               all-zero placeholder (measured; core ignores it)
#   <home>/DISK/
#     SWXCV110.d88             S-OS SWORD (Tsukushi edition) -- THE SENTINEL
#     LosAngeles.d88           L-os Angeles -- THE SENTINEL
#     ldsys.d88                LSX-Dodgers (CP/M-80 compatible OS) -- GitHub
#
# A file that already exists (size > 0) is never overwritten: its download,
# extraction and generation are all skipped.
#
# Usage:
#   python3 neocscp_home_assets.py --target-dir <home folder>
#   python3 neocscp_home_assets.py --target-dir <home folder> --check
#
# Exit code: 0 when everything required is in place, 1 otherwise.
# Requires: Python 3, Pillow, fontTools (font generation only).

import argparse
import io
import json
import os
import sys
import tempfile
import urllib.request
import zipfile

USER_AGENT = "neocscp-home-assets/1.0"

ROM_REPO = "meister68k/X1_compatible_rom"
FONT_REPO = "meister68k/X1_compatible_font"
LSX_REPO = "tablacus/LSX-Dodgers"
DOTGOTHIC_URL = ("https://github.com/google/fonts/raw/main/"
                 "ofl/dotgothic16/DotGothic16-Regular.ttf")
SENTINEL = "http://www.retropc.net/ohishi/s-os"

# name in DISK/, (kind, locator, member basename)
#   kind "zip-url": locator is a direct zip URL
#   kind "github-release": locator is a GitHub repo; the .zip asset of the
#   latest release is used
DISKS = [
    ("SWXCV110.d88", "zip-url", SENTINEL + "/SWXCV110.zip", "SWXCV110.d88"),
    ("LosAngeles.d88", "zip-url", SENTINEL + "/LosAngeles.zip", "LosAngeles.d88"),
    ("ldsys.d88", "github-release", LSX_REPO, "ldsys.d88"),
]

ROM_FONT_SIZES = {
    "FNT0808.X1": 2048,
    "CGROM.X1": 2048,
    "FNT0816.X1": 4096,
    "FNT1616.X1": 306176,
    "PCG0808.X1": 6144,
}


def present(path):
    return os.path.isfile(path) and os.path.getsize(path) > 0


def fetch_bytes(url):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=120) as r:
        return r.read()


def github_latest_zip_url(repo):
    api = "https://api.github.com/repos/%s/releases/latest" % repo
    data = json.loads(fetch_bytes(api).decode("utf-8"))
    for asset in data.get("assets", []):
        if asset["name"].endswith(".zip"):
            return asset["browser_download_url"]
    raise RuntimeError("no .zip asset in latest release of " + repo)


def zip_member_by_basename(zip_bytes, basename):
    with zipfile.ZipFile(io.BytesIO(zip_bytes)) as z:
        for name in z.namelist():
            if os.path.basename(name) == basename:
                return z.read(name)
    raise RuntimeError("member %s not found in archive" % basename)


# ---------------------------------------------------------------- fonts ---

RENDER_SIZE = 16           # DotGothic16 is designed to be rendered at 16px
PIXEL_THRESHOLD = 128      # of 255


class DotGothic:
    """Rasterizes DotGothic16 glyphs onto the 16-dot design grid.

    The glyphs live on a 16x16 dot grid spanning the OS/2 typo box
    (y in [-120, 880] of a 1000-unit em). At the native 16px size the
    hhea box is 24px tall and the typo box starts 4.48px down, so the
    cell is the 16 rows starting at that offset (rounded to 4, which
    matches where full-height glyphs actually land). Ink in the one
    box row below the cell (e.g. the underscore, whose outline ends
    exactly on the typo box bottom edge) is folded into the last row.
    """

    def __init__(self, ttf_path):
        from PIL import ImageFont
        from fontTools.ttLib import TTFont
        tt = TTFont(ttf_path)
        self.cmap = tt.getBestCmap()
        upem = tt["head"].unitsPerEm
        scale = RENDER_SIZE / float(upem)
        self.typo_top = int(round((tt["hhea"].ascent
                                   - tt["OS/2"].sTypoAscender) * scale))
        self.font = ImageFont.truetype(ttf_path, RENDER_SIZE)
        ascent, descent = self.font.getmetrics()
        self.box_h = ascent + descent

    def glyph(self, ch, fullwidth):
        """Returns 16 rows of pixel columns (16 or 8 wide), 0/1 ints."""
        from PIL import Image, ImageDraw
        cols = 16 if fullwidth else 8
        width_px = RENDER_SIZE if fullwidth else RENDER_SIZE // 2
        if ord(ch) not in self.cmap:
            return [[0] * cols for _ in range(16)]
        canvas = Image.new("L", (width_px, self.box_h), 0)
        draw = ImageDraw.Draw(canvas)
        draw.text((0, 0), ch, fill=255, font=self.font)
        px = canvas.load()
        rows = []
        for y in range(16):
            by = self.typo_top + y
            row = [1 if px[x, by] >= PIXEL_THRESHOLD else 0
                   for x in range(cols)]
            if y == 15 and by + 1 < self.box_h:
                for x in range(cols):
                    if px[x, by + 1] >= PIXEL_THRESHOLD:
                        row[x] = 1
            rows.append(row)
        return rows


def pack_row(bits):
    v = 0
    for b in bits:
        v = (v << 1) | b
    return v


def gen_fnt1616(dg):
    """SJIS order per DISPLAY::jis2knj (src/vm/x1/display.cpp):
    0x8140-0x84BF, 0x8890-0x9FFF, 0xE040-0xEAAF; each glyph 32 bytes,
    rows interleaved (even byte = left half row, odd = right half)."""
    out = bytearray()
    for lo, hi in ((0x8140, 0x84C0), (0x8890, 0xA000), (0xE040, 0xEAB0)):
        for sjis in range(lo, hi):
            ch = None
            try:
                decoded = bytes((sjis >> 8, sjis & 0xFF)).decode("cp932")
                if len(decoded) == 1:
                    ch = decoded
            except UnicodeDecodeError:
                pass
            rows = dg.glyph(ch, True) if ch else [[0] * 16 for _ in range(16)]
            for r in range(16):
                out.append(pack_row(rows[r][:8]))
                out.append(pack_row(rows[r][8:]))
    return bytes(out)


def gen_fnt0816(dg):
    """Codes 0x00-0xFF, 16 bytes each (8x16). 0x20-0x7E ASCII,
    0xA1-0xDF halfwidth katakana (U+FF61-U+FF9F), rest zero
    (0x7F and 0xE0-0xFF are overwritten by the core after load)."""
    out = bytearray()
    for code in range(256):
        ch = None
        if 0x20 <= code <= 0x7E:
            ch = chr(code)
        elif 0xA1 <= code <= 0xDF:
            ch = chr(0xFF61 + (code - 0xA1))
        rows = dg.glyph(ch, False) if ch else [[0] * 8 for _ in range(16)]
        for r in range(16):
            out.append(pack_row(rows[r]))
    return bytes(out)


# ----------------------------------------------------------------- main ---

class Reporter:
    def __init__(self):
        self.failed = []

    def ok(self, msg):
        print(msg)

    def fail(self, name, why):
        print("FAILED %s: %s" % (name, why))
        self.failed.append(name)


def place(rep, dest, data):
    with open(dest, "wb") as f:
        f.write(data)
    rep.ok("placed %s (%d bytes)" % (dest, len(data)))


def run(target):
    rep = Reporter()
    cscp_dir = os.path.join(target, "CommonSourceCodeProject")
    disk_dir = os.path.join(target, "DISK")
    os.makedirs(cscp_dir, exist_ok=True)
    os.makedirs(disk_dir, exist_ok=True)

    def dest(name):
        return os.path.join(cscp_dir, name)

    missing = {n: not present(dest(n)) for n in
               ["IPLROM.X1", "IPLROM.X1T", "FNT0808.X1", "CGROM.X1",
                "FNT0816.X1", "FNT1616.X1", "PCG0808.X1"]}
    for name, is_missing in missing.items():
        if not is_missing:
            rep.ok("skipped %s (exists)" % dest(name))

    with tempfile.TemporaryDirectory(prefix="neocscp-assets-") as tmp:
        def get_zip(repo_or_url, kind, key):
            path = os.path.join(tmp, key)
            if not os.path.exists(path):
                url = (github_latest_zip_url(repo_or_url)
                       if kind == "github-release" else repo_or_url)
                with open(path, "wb") as f:
                    f.write(fetch_bytes(url))
            with open(path, "rb") as f:
                return f.read()

        # --- IPL ROM (compatible) ---
        if missing["IPLROM.X1"] or missing["IPLROM.X1T"]:
            try:
                z = get_zip(ROM_REPO, "github-release", "rom.zip")
                bin_data = zip_member_by_basename(z, "X1_compatible_rom.bin")
                for name in ("IPLROM.X1", "IPLROM.X1T"):
                    if missing[name]:
                        place(rep, dest(name), bin_data)
            except Exception as e:  # noqa: BLE001 - reported, run continues
                for name in ("IPLROM.X1", "IPLROM.X1T"):
                    if missing[name]:
                        rep.fail(name, e)

        # --- 8x8 font (compatible) and CGROM (same bytes) ---
        fnt0808 = None
        if present(dest("FNT0808.X1")):
            with open(dest("FNT0808.X1"), "rb") as f:
                fnt0808 = f.read()
        elif missing["FNT0808.X1"] or missing["CGROM.X1"]:
            try:
                z = get_zip(FONT_REPO, "github-release", "font.zip")
                fnt0808 = zip_member_by_basename(z, "FNT0808.X1")
            except Exception as e:  # noqa: BLE001
                rep.fail("FNT0808.X1", e)
        if fnt0808 is not None:
            if missing["FNT0808.X1"]:
                place(rep, dest("FNT0808.X1"), fnt0808)
            if missing["CGROM.X1"]:
                place(rep, dest("CGROM.X1"), fnt0808)

        # --- generated fonts from DotGothic16 ---
        if missing["FNT1616.X1"] or missing["FNT0816.X1"]:
            try:
                ttf_path = os.path.join(tmp, "DotGothic16-Regular.ttf")
                with open(ttf_path, "wb") as f:
                    f.write(fetch_bytes(DOTGOTHIC_URL))
                dg = DotGothic(ttf_path)
                if missing["FNT1616.X1"]:
                    place(rep, dest("FNT1616.X1"), gen_fnt1616(dg))
                if missing["FNT0816.X1"]:
                    place(rep, dest("FNT0816.X1"), gen_fnt0816(dg))
            except Exception as e:  # noqa: BLE001
                for name in ("FNT1616.X1", "FNT0816.X1"):
                    if missing[name]:
                        rep.fail(name, e)

        # --- PCG placeholder ---
        if missing["PCG0808.X1"]:
            place(rep, dest("PCG0808.X1"), bytes(6144))

        # --- OS disks ---
        for name, kind, locator, member in DISKS:
            dpath = os.path.join(disk_dir, name)
            if present(dpath):
                rep.ok("skipped %s (exists)" % dpath)
                continue
            try:
                z = get_zip(locator, kind, "disk-" + name + ".zip")
                place(rep, dpath, zip_member_by_basename(z, member))
            except Exception as e:  # noqa: BLE001
                rep.fail(name, e)

    still = [n for n in ["IPLROM.X1", "IPLROM.X1T", "FNT0808.X1",
                         "CGROM.X1", "FNT0816.X1", "FNT1616.X1",
                         "PCG0808.X1"]
             if not present(dest(n))]
    still += [n for n, *_ in DISKS
              if not present(os.path.join(disk_dir, n))]
    if still:
        print("still missing: " + ", ".join(still))
    return 1 if (rep.failed or still) else 0


def check(target):
    cscp_dir = os.path.join(target, "CommonSourceCodeProject")
    disk_dir = os.path.join(target, "DISK")
    bad = 0
    for name in ("IPLROM.X1", "IPLROM.X1T"):
        p = os.path.join(cscp_dir, name)
        status = "OK (%d bytes)" % os.path.getsize(p) if present(p) \
            else "MISSING"
        if not present(p):
            bad += 1
        print("%s: %s" % (name, status))
    for name, size in ROM_FONT_SIZES.items():
        p = os.path.join(cscp_dir, name)
        if not present(p):
            print("%s: MISSING" % name)
            bad += 1
        elif os.path.getsize(p) != size:
            print("%s: BAD SIZE %d (expected %d)"
                  % (name, os.path.getsize(p), size))
            bad += 1
        else:
            print("%s: OK (%d bytes)" % (name, size))
    for name, *_ in DISKS:
        p = os.path.join(disk_dir, name)
        status = "OK (%d bytes)" % os.path.getsize(p) if present(p) \
            else "MISSING"
        if not present(p):
            bad += 1
        print("DISK/%s: %s" % (name, status))
    return 1 if bad else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--target-dir", required=True,
                    help="the NeoCSCP home folder to fill in")
    ap.add_argument("--check", action="store_true",
                    help="only verify what is in place; download nothing")
    args = ap.parse_args(argv)
    if args.check:
        return check(args.target_dir)
    return run(args.target_dir)


if __name__ == "__main__":
    sys.exit(main())
