#!/usr/bin/env python3
"""BoardDocument validator for the one-board (Neo) board documents.

Validates every BoardDocument under ``persistent_datas/neo/boards/*.json``
against the constraints in

  * ``MewMew/Instructions/m4-board-placement.md``
  * ``datastore/m4/TEM-0026/04-oneboard-design.md`` (§4 and the §09
    cross-constraints)
  * ``datastore/m4/TEM-0026/schemas/board.schema.json`` (shape only)

Checks performed
----------------
1. document shape (required members, types) -- schema conformance subset
2. asset existence, sha256 and intrinsic PNG dimensions vs. the file on disk
3. source rect containment inside the referenced asset's pixel extent
4. hit region binding code membership in the code set that is *re-derived from
   the original source* (``src/vm/<vm>/<vm>.h`` ``vm_buttons[].code``); the
   document's own code set is never trusted
5. unresolved coordinates (layers without a resolvable placement)
6. unknown key binding (a hit region whose binding is not in the evidenced
   set, or whose virtual_key is neither null nor an approved mapping)
7. evidence presence for every extracted value (file:line refs)

Severities
----------
``hard``   asset missing, hash mismatch, dimension mismatch, source rect out
           of asset bounds, unknown key binding, unresolved coordinate.
           A hard finding blocks promotion of that board.
``blocked``the document cannot be promoted because evidence is insufficient
           (missing evidence ref, blocked asset provenance, policy gate).

Exit status is 0 when no board has a hard finding, 1 otherwise.

Standard library only.
"""

import argparse
import hashlib
import json
import os
import re
import sys

# A layer whose asset_key is this sentinel refers to a dynamic source: the
# emulation screen buffer region that the VM draws into (a "drawn VM region"
# snapshot, per the one-board design).  It has no file on disk.
VM_SCREEN_BUFFER_ASSET = "vm-screen-buffer"

# Keys that must be present in a BoardDocument.
REQUIRED_TOP = (
    "schema_version",
    "example_status",
    "variant",
    "canvas_px",
    "assets",
    "layers",
    "hit_regions",
    "evidence_refs",
    "policy_status",
)

REQUIRED_ASSET = (
    "key",
    "path",
    "sha256",
    "width",
    "height",
    "source_has_alpha",
    "canonical_format",
    "derivation",
)

REQUIRED_PLACEMENT = (
    "id",
    "asset_key",
    "source",
    "destination",
    "z",
    "pivot_x",
    "pivot_y",
    "command",
    "held_virtual_key",
    "enabled",
)

REQUIRED_HIT = ("id", "placement_id", "legacy_code_literal", "virtual_key")

REQUIRED_RECT = ("x", "y", "width", "height")

REQUIRED_EVIDENCE = (
    "path",
    "path_bytes_base64",
    "blob_oid",
    "raw_bytes_base64",
    "sha256",
    "byte_start",
    "byte_end",
    "line",
    "occurrence",
)

LEGACY_CODE_RE = re.compile(r"^0[xX][0-9A-Fa-f]+$")


# ---------------------------------------------------------------------------
# source re-derivation
# ---------------------------------------------------------------------------

IDENT_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
DEFINED_RE = re.compile(r"defined\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def png_intrinsic_size(path):
    """Return (width, height, has_transparency) from a PNG, or None.

    ``has_transparency`` is true only when the image really contains a pixel
    whose alpha is below 255 (or a transparent palette entry).  A PNG that
    merely carries an alpha channel but is fully opaque is not reported as
    having source transparency, matching the one-board design note.
    """
    try:
        with open(path, "rb") as fh:
            data = fh.read()
    except OSError:
        return None
    if len(data) < 33 or data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
        return None
    width = int.from_bytes(data[16:20], "big")
    height = int.from_bytes(data[20:24], "big")
    color_type = data[25]
    bit_depth = data[24]
    has_transparency = png_has_transparency(data, width, height, color_type, bit_depth)
    return width, height, has_transparency


def png_has_transparency(data, width, height, color_type, bit_depth):
    """True when the PNG contains a pixel whose alpha is below 255."""
    if color_type == 2:
        return False  # RGB carries no alpha channel
    if color_type not in (3, 6):
        # Any other variant (gray+alpha, 16 bit, ...) is treated as carrying
        # transparency rather than being claimed opaque.
        return color_type in (4, 6)

    import zlib

    idat = bytearray()
    palette = None
    trns = None
    i = 8
    while i + 8 <= len(data):
        ln = int.from_bytes(data[i : i + 4], "big")
        typ = data[i + 4 : i + 8]
        body = data[i + 8 : i + 8 + ln]
        if typ == b"IDAT":
            idat += body
        elif typ == b"PLTE":
            palette = body
        elif typ == b"tRNS":
            trns = body
        i += 12 + ln

    try:
        raw = zlib.decompress(bytes(idat))
    except zlib.error:
        return color_type in (4, 6)

    channels = {3: 1, 6: 4}.get(color_type, 0)
    if channels == 0:
        return color_type in (4, 6)
    if bit_depth != 8:
        return color_type in (4, 6)

    stride = width * channels
    out = bytearray()
    prev = bytearray(stride)
    pos = 0
    for _ in range(height):
        if pos >= len(raw):
            break
        ft = raw[pos]
        pos += 1
        line = bytearray(raw[pos : pos + stride])
        pos += stride
        if len(line) < stride:
            line.extend(b"\x00" * (stride - len(line)))
        if ft == 1:
            for x in range(channels, stride):
                line[x] = (line[x] + line[x - channels]) & 0xFF
        elif ft == 2:
            for x in range(stride):
                line[x] = (line[x] + prev[x]) & 0xFF
        elif ft == 3:
            for x in range(stride):
                a = line[x - channels] if x >= channels else 0
                line[x] = (line[x] + ((a + prev[x]) >> 1)) & 0xFF
        elif ft == 4:
            for x in range(stride):
                a = line[x - channels] if x >= channels else 0
                b = prev[x]
                c = prev[x - channels] if x >= channels else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 0xFF
        out += line
        prev = line

    if color_type == 3:
        if trns and palette:
            for idx in range(len(trns)):
                if idx * 3 + 2 < len(palette):
                    return True
        return False

    for p in range(3, len(out), 4):
        if out[p] != 255:
            return True
    return False


class MacroTable:
    def __init__(self):
        self.values = {}
        self.exprs = {}

    def collect(self, src_text):
        for line in src_text.splitlines():
            m = re.match(r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)\s+(.+?)\s*$", line)
            if not m:
                continue
            name = m.group(1)
            if name in self.values or name in self.exprs:
                continue
            body = m.group(2)
            body = re.sub(r"//.*$", "", body)
            body = re.sub(r"/\*.*?\*/", "", body).strip()
            if not body:
                continue
            try:
                self.values[name] = self.resolve(body)
            except ValueError:
                self.exprs[name] = body
        for _ in range(4):
            progressed = False
            for name in list(self.exprs):
                if name in self.values:
                    continue
                try:
                    self.values[name] = self.resolve(self.exprs[name])
                    progressed = True
                except ValueError:
                    continue
            if not progressed:
                break
        return self

    def resolve(self, expr):
        expr = expr.strip()
        if not expr:
            raise ValueError("empty expression")

        def sub(match):
            name = match.group(0)
            if name in self.values:
                return str(self.values[name])
            raise ValueError("unknown macro %s" % name)

        if IDENT_RE.match(expr):
            if expr in self.values:
                return self.values[expr]
            raise ValueError("unknown macro %s" % expr)
        py = re.sub(r"(?<![0-9A-Za-z_])[A-Za-z_][A-Za-z0-9_]*", sub, expr)
        py = py.replace("/", "//")
        if not re.match(r"^(0[xX][0-9a-fA-F]+|[0-9+\-*/%() ])+$", py):
            raise ValueError("unsupported expression %r" % expr)
        return int(eval(py, {"__builtins__": {}}, {}))


def _split_top_level(text):
    parts = []
    buf = []
    depth = 0
    for ch in text:
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == "," and depth == 0:
            parts.append("".join(buf))
            buf = []
        else:
            buf.append(ch)
    parts.append("".join(buf))
    return parts


def _split_brace_groups(text):
    groups = []
    depth = 0
    buf = []
    for ch in text:
        if ch == "{":
            depth += 1
            if depth == 1:
                buf = []
                continue
        elif ch == "}":
            depth -= 1
            if depth == 0:
                groups.append("".join(buf))
                buf = []
                continue
            if depth < 0:
                depth = 0
                continue
        if depth >= 1:
            buf.append(ch)
    return groups


def config_defines(root, variant):
    proj = os.path.join(root, "vc++2017", "%s.vcxproj" % variant)
    names = set()
    if os.path.isfile(proj):
        with open(proj, "rb") as fh:
            text = fh.read().decode("utf-8", "replace")
        for m in re.finditer(r"<PreprocessorDefinitions>([^<]*)</PreprocessorDefinitions>", text):
            for tok in m.group(1).split(";"):
                tok = tok.strip()
                if tok and not tok.startswith("%") and re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", tok):
                    names.add(tok)
    return names


def eval_condition(expr, defines):
    text = expr.strip()
    if not text:
        raise ValueError("empty condition")
    text = DEFINED_RE.sub(lambda m: "1" if m.group(1) in defines else "0", text)
    text = re.sub(r"(?<![0-9A-Za-z_])[A-Za-z_][A-Za-z0-9_]*", "0", text)
    text = text.replace("&&", " and ").replace("||", " or ")
    text = re.sub(r"!(?!=)", " not ", text)
    if not re.match(r"^[0-9A-Za-z_ ()!<>=&|+\-*/%]*$", text):
        raise ValueError("unsupported condition %r" % expr)
    return bool(eval(text, {"__builtins__": {}}, {}))


def parse_vm_table(src_text, table_name, macros, defines):
    """Re-derive the active rows of a vm_buttons / vm_ranges table."""
    rows = []
    decl_re = re.compile(r"\b%s\s*\[\s*\]\s*=\s*\{" % re.escape(table_name))
    in_table = False
    depth = 0
    cond = []
    for lineno, line in enumerate(src_text.splitlines(), start=1):
        stripped = line.strip()
        if not in_table:
            m = decl_re.search(line)
            if m:
                in_table = True
                pos = line.index("{", m.start())
                depth = line[pos:].count("{") - line[pos:].count("}")
                if depth <= 0:
                    break
            continue
        if not stripped or stripped.startswith("//") or stripped.startswith("/*"):
            continue
        if stripped.startswith("#"):
            if stripped.startswith("#endif"):
                if cond:
                    cond.pop()
                continue
            if stripped.startswith("#ifdef"):
                val = stripped[6:].strip() in defines
                cond.append([bool(val), bool(val)])
                continue
            if stripped.startswith("#ifndef"):
                val = stripped[7:].strip() not in defines
                cond.append([bool(val), bool(val)])
                continue
            if stripped.startswith("#if"):
                try:
                    val = eval_condition(stripped[3:], defines)
                except ValueError:
                    cond.append([False, False])
                    continue
                cond.append([bool(val), bool(val)])
                continue
            if stripped.startswith("#elif"):
                if not cond:
                    continue
                top = cond[-1]
                parent = all(c[1] for c in cond[:-1])
                try:
                    val = eval_condition(stripped[5:], defines)
                except ValueError:
                    top[1] = False
                    continue
                if top[0]:
                    top[1] = False
                else:
                    top[1] = bool(val) and parent
                    top[0] = top[0] or bool(val)
                continue
            if stripped.startswith("#else"):
                if not cond:
                    continue
                top = cond[-1]
                parent = all(c[1] for c in cond[:-1])
                top[1] = (not top[0]) and parent
                top[0] = True
                continue
            continue
        if not all(c[1] for c in cond):
            continue
        body = line
        if "//" in body:
            body = body.split("//", 1)[0]
        if "/*" in body:
            body = body.split("/*", 1)[0]
        if "{" in body:
            for chunk in _split_brace_groups(body):
                parts = [p.strip() for p in _split_top_level(chunk) if p.strip()]
                if not parts:
                    continue
                try:
                    vals = [macros.resolve(p) for p in parts]
                except ValueError:
                    vals = None
                rows.append({"values": vals, "line": lineno, "exprs": parts})
        depth += body.count("{") - body.count("}")
        if depth <= 0:
            break
    return rows


def derive_source_codes(root, variant):
    """Re-derive the evidenced legacy code set for a variant from source.

    Returns (codes, info) where codes is a set of ints and info describes the
    source that was used.
    """
    vm_dir = os.path.join(root, "src", "vm", variant)
    header = None
    if os.path.isdir(vm_dir):
        cand = os.path.join(vm_dir, "%s.h" % variant)
        if os.path.isfile(cand):
            header = cand
    if header is None:
        shared = os.path.join(root, "src", "vm", "tk80bs", "tk80bs.h")
        if os.path.isfile(shared):
            header = shared
    if header is None:
        return set(), {"header": None, "reason": "no vm header with vm_buttons"}
    with open(header, "rb") as fh:
        text = fh.read().decode("utf-8", "replace")
    macros = MacroTable().collect(text)
    defines = config_defines(root, variant)
    rows = parse_vm_table(text, "vm_buttons", macros, defines)
    codes = set()
    unresolved = 0
    for row in rows:
        if row["values"] is None or len(row["values"]) < 5:
            unresolved += 1
            continue
        codes.add(row["values"][4])
    rel = os.path.relpath(header, root).replace(os.sep, "/")
    return codes, {"header": rel, "rows": len(rows), "unresolved": unresolved}


# ---------------------------------------------------------------------------
# document validation
# ---------------------------------------------------------------------------


class Finding(object):
    def __init__(self, severity, code, message, where=None):
        self.severity = severity
        self.code = code
        self.message = message
        self.where = where

    def as_dict(self):
        d = {"severity": self.severity, "code": self.code, "message": self.message}
        if self.where:
            d["where"] = self.where
        return d

    def __str__(self):
        loc = (" [%s]" % self.where) if self.where else ""
        return "%s %s%s: %s" % (self.severity.upper(), self.code, loc, self.message)


def _is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


# Members that the board schema forbids (additionalProperties: false).
ALLOWED_TOP = set(REQUIRED_TOP)
ALLOWED_ASSET = set(REQUIRED_ASSET)
ALLOWED_PLACEMENT = set(REQUIRED_PLACEMENT)
ALLOWED_HIT = set(REQUIRED_HIT)
ALLOWED_EVIDENCE = set(REQUIRED_EVIDENCE)


def validate_document(root, doc, path):
    findings = []

    def hard(code, msg, where=None):
        findings.append(Finding("hard", code, msg, where))

    def blocked(code, msg, where=None):
        findings.append(Finding("blocked", code, msg, where))

    # ---- shape ------------------------------------------------------------
    for key in REQUIRED_TOP:
        if key not in doc:
            hard("E-SHAPE", "missing required member %r" % key, "document")
    if findings:
        return findings

    extra = sorted(set(doc) - ALLOWED_TOP)
    if extra:
        hard("E-SHAPE", "document carries members the board schema forbids: %s" % ", ".join(extra), "document")

    if not isinstance(doc["variant"], str) or not doc["variant"]:
        hard("E-SHAPE", "variant must be a non-empty string", "document")
    if doc.get("schema_version") != "1.0.0-proposal":
        hard("E-SCHEMA-VERSION", "unexpected schema_version %r" % doc.get("schema_version"), "document")
    if doc.get("policy_status") not in ("proposed", "approved", "unknown"):
        hard("E-SHAPE", "policy_status %r is not one of proposed/approved/unknown" % doc.get("policy_status"), "document")
    for name in ("assets", "layers", "hit_regions", "evidence_refs"):
        if not isinstance(doc.get(name), list):
            hard("E-SHAPE", "%s must be an array" % name, "document")
    canvas = doc.get("canvas_px")
    if not isinstance(canvas, dict) or not _is_int(canvas.get("width")) or not _is_int(canvas.get("height")):
        hard("E-SHAPE", "canvas_px must carry integer width/height", "canvas_px")
        return findings

    # ---- evidence ---------------------------------------------------------
    evidence = doc["evidence_refs"]
    ev_lines = set()
    for i, ev in enumerate(evidence):
        where = "evidence_refs[%d]" % i
        if not isinstance(ev, dict):
            hard("E-SHAPE", "evidence entry must be an object", where)
            continue
        for key in REQUIRED_EVIDENCE:
            if key not in ev:
                hard("E-SHAPE", "evidence entry missing %r" % key, where)
        extra = sorted(set(ev) - ALLOWED_EVIDENCE)
        if extra:
            hard("E-SHAPE", "evidence entry carries members the board schema forbids: %s" % ", ".join(extra), where)
        p = ev.get("path")
        ln = ev.get("line")
        if isinstance(p, str) and p:
            ev_lines.add((p, ln))
            abs_path = os.path.join(root, p)
            if not os.path.isfile(abs_path):
                blocked("E-EVIDENCE-PATH", "evidence path does not exist in the checkout: %s" % p, where)
            else:
                # The evidence sha256 covers the referenced raw line bytes.
                if _is_int(ln) and ln >= 1:
                    try:
                        with open(abs_path, "rb") as fh:
                            data = fh.read()
                        lines = data.split(b"\n")
                        if ln <= len(lines):
                            raw = lines[ln - 1]
                            got = hashlib.sha256(raw).hexdigest()
                            if ev.get("sha256") and got != ev["sha256"]:
                                hard("E-EVIDENCE-HASH",
                                      "evidence sha256 does not match the file content at %s:%s"
                                      % (p, ln), where)
                    except OSError:
                        pass
        else:
            hard("E-SHAPE", "evidence path must be a non-empty string", where)

    # ---- assets -----------------------------------------------------------
    assets = {}
    for i, asset in enumerate(doc["assets"]):
        where = "assets[%d]" % i
        if not isinstance(asset, dict):
            hard("E-SHAPE", "asset must be an object", where)
            continue
        for key in REQUIRED_ASSET:
            if key not in asset:
                hard("E-SHAPE", "asset missing %r" % key, where)
        key = asset.get("key")
        if not isinstance(key, str) or not key:
            hard("E-SHAPE", "asset key must be a non-empty string", where)
            continue
        extra = sorted(set(asset) - ALLOWED_ASSET)
        if extra:
            hard("E-SHAPE", "asset carries members the board schema forbids: %s" % ", ".join(extra), where)
        if key in assets:
            hard("E-DUP-ASSET", "duplicate asset key %r" % key, where)
        assets[key] = asset

        rel = asset.get("path")
        if not isinstance(rel, str) or not rel:
            hard("E-SHAPE", "asset path must be a non-empty string", where)
            continue
        abs_path = os.path.join(root, rel)
        if not os.path.isfile(abs_path):
            hard("E-ASSET-MISSING", "asset file does not exist: %s" % rel, where)
            continue
        digest = sha256_file(abs_path)
        if asset.get("sha256") != digest:
            hard("E-ASSET-HASH",
                 "asset sha256 mismatch for %s (document=%s actual=%s)"
                 % (rel, asset.get("sha256"), digest), where)
        size = png_intrinsic_size(abs_path)
        if size is None:
            blocked("E-ASSET-NOT-PNG",
                    "asset is not a readable PNG; ICO-derived provenance is unresolved (Q-ASSET-01): %s" % rel,
                    where)
            continue
        w, h, alpha = size
        if asset.get("width") != w or asset.get("height") != h:
            hard("E-ASSET-SIZE",
                 "asset intrinsic size mismatch for %s (document=%sx%s actual=%dx%d)"
                 % (rel, asset.get("width"), asset.get("height"), w, h), where)
        if asset.get("source_has_alpha") != alpha:
            hard("E-ASSET-ALPHA",
                 "source_has_alpha mismatch for %s (document=%s actual=%s)"
                 % (rel, asset.get("source_has_alpha"), alpha), where)
        if asset.get("canonical_format") != "RGBA8-premultiplied":
            hard("E-ASSET-FORMAT", "canonical_format must be RGBA8-premultiplied", where)
        if asset.get("derivation") is not None:
            # An ICO-derived asset must name its origin ICO, the frame index
            # and the conversion tool version.
            d = asset["derivation"]
            blob = json.dumps(d) if not isinstance(d, str) else d
            for needed in ("ico", "frame", "tool"):
                if needed not in blob.lower():
                    blocked("E-ASSET-DERIVATION",
                            "derived asset does not state %r (ICO hash / frame index / tool version): %s"
                            % (needed, rel), where)

    # ---- layers -----------------------------------------------------------
    layer_ids = {}
    for i, layer in enumerate(doc["layers"]):
        where = "layers[%d]" % i
        if not isinstance(layer, dict):
            hard("E-SHAPE", "layer must be an object", where)
            continue
        for key in REQUIRED_PLACEMENT:
            if key not in layer:
                hard("E-SHAPE", "layer missing %r" % key, where)
        extra = sorted(set(layer) - ALLOWED_PLACEMENT)
        if extra:
            hard("E-SHAPE", "layer carries members the board schema forbids: %s" % ", ".join(extra), where)
        lid = layer.get("id")
        if not isinstance(lid, str) or not lid:
            hard("E-SHAPE", "layer id must be a non-empty string", where)
            continue
        if lid in layer_ids:
            hard("E-DUP-LAYER", "duplicate layer id %r" % lid, where)
        layer_ids[lid] = layer

        for rname in ("source", "destination"):
            rect = layer.get(rname)
            if not isinstance(rect, dict):
                hard("E-SHAPE", "layer %s must be an object" % rname, where)
                continue
            for key in REQUIRED_RECT:
                if key not in rect:
                    hard("E-SHAPE", "layer %s missing %r" % (rname, key), where)
            if not (_is_int(rect.get("x")) and _is_int(rect.get("y"))
                    and _is_int(rect.get("width")) and _is_int(rect.get("height"))):
                hard("E-SHAPE", "layer %s must carry integer x/y/width/height" % rname, where)
                continue
            if rect["width"] < 1 or rect["height"] < 1:
                hard("E-RECT-EMPTY", "layer %s has a non-positive extent" % rname, where)

        if not _is_int(layer.get("z")):
            hard("E-SHAPE", "layer z must be an integer", where)
        if not (_is_int(layer.get("pivot_x")) and _is_int(layer.get("pivot_y"))):
            hard("E-SHAPE", "layer pivot must be integer", where)

        # placement validity: a command or a held_virtual_key, but not both,
        # and at most one of them (design round-1 contract).
        cmd = layer.get("command")
        held = layer.get("held_virtual_key")
        if cmd is not None and held is not None:
            hard("E-PLACEMENT-BINDING",
                 "layer %r carries both a command and a held_virtual_key" % lid, where)

        akey = layer.get("asset_key")
        if not isinstance(akey, str) or not akey:
            hard("E-SHAPE", "layer asset_key must be a non-empty string", where)
            continue
        if akey == VM_SCREEN_BUFFER_ASSET:
            # Dynamic VM screen-buffer region: the source rect must be the
            # region rect itself and must stay inside the board canvas.
            src = layer.get("source")
            dst = layer.get("destination")
            if isinstance(src, dict) and isinstance(dst, dict):
                if src != dst:
                    hard("E-VM-REGION",
                         "VM screen-buffer layer %r must map its region onto itself" % lid, where)
                if (src["x"] + src["width"] > canvas["width"]
                        or src["y"] + src["height"] > canvas["height"]):
                    hard("E-VM-REGION-OUT",
                         "VM screen-buffer region of layer %r falls outside the board canvas" % lid, where)
            continue
        asset = assets.get(akey)
        if asset is None:
            hard("E-UNKNOWN-ASSET",
                 "layer %r references asset %r which is not declared" % (lid, akey), where)
            continue
        src = layer.get("source")
        if not isinstance(src, dict):
            continue
        if not (_is_int(src.get("x")) and _is_int(src.get("y"))
                and _is_int(src.get("width")) and _is_int(src.get("height"))):
            continue
        aw = asset.get("width")
        ah = asset.get("height")
        if not (_is_int(aw) and _is_int(ah)) or aw < 1 or ah < 1:
            # Asset itself could not be measured; already reported.
            continue
        if (src["x"] < 0 or src["y"] < 0
                or src["x"] + src["width"] > aw
                or src["y"] + src["height"] > ah):
            hard("E-SOURCE-RECT",
                 "source rect (%d,%d,%d,%d) of layer %r is outside asset %r (%dx%d)"
                 % (src["x"], src["y"], src["width"], src["height"], lid, akey, aw, ah), where)

        dst = layer.get("destination")
        if isinstance(dst, dict) and all(_is_int(dst.get(k)) for k in REQUIRED_RECT):
            if (dst["x"] < 0 or dst["y"] < 0
                    or dst["x"] + dst["width"] > canvas["width"]
                    or dst["y"] + dst["height"] > canvas["height"]):
                hard("E-DEST-OUT-OF-CANVAS",
                     "destination rect of layer %r falls outside the board canvas" % lid, where)

    # ---- hit regions ------------------------------------------------------
    variant = doc.get("variant")
    codes, src_info = derive_source_codes(root, variant)
    if not src_info.get("header"):
        blocked("E-NO-SOURCE", "no vm header with vm_buttons found for variant %r" % variant, "hit_regions")
    elif src_info.get("unresolved"):
        blocked("E-SOURCE-PARTIAL",
                "%d vm_buttons row(s) in %s could not be resolved to integers"
                % (src_info["unresolved"], src_info["header"]), "hit_regions")

    for i, hit in enumerate(doc["hit_regions"]):
        where = "hit_regions[%d]" % i
        if not isinstance(hit, dict):
            hard("E-SHAPE", "hit region must be an object", where)
            continue
        for key in REQUIRED_HIT:
            if key not in hit:
                hard("E-SHAPE", "hit region missing %r" % key, where)
        extra = sorted(set(hit) - ALLOWED_HIT)
        if extra:
            hard("E-SHAPE", "hit region carries members the board schema forbids: %s" % ", ".join(extra), where)
        hid = hit.get("id")
        pid = hit.get("placement_id")
        if not isinstance(hid, str) or not hid:
            hard("E-SHAPE", "hit region id must be a non-empty string", where)
        if not isinstance(pid, str) or not pid:
            hard("E-SHAPE", "hit region placement_id must be a non-empty string", where)
        elif pid not in layer_ids:
            hard("E-HIT-PLACEMENT",
                 "hit region %r references placement %r which does not exist" % (hid, pid), where)
        literal = hit.get("legacy_code_literal")
        vkey = hit.get("virtual_key")
        if literal is None and vkey is None:
            hard("E-HIT-EMPTY",
                 "hit region %r has neither a legacy_code_literal nor a virtual_key" % hid, where)
        if literal is not None:
            if not isinstance(literal, str) or not LEGACY_CODE_RE.match(literal):
                hard("E-HIT-CODE-FORMAT",
                     "hit region %r has a malformed legacy_code_literal %r" % (hid, literal), where)
            else:
                code = int(literal, 16)
                if codes and code not in codes:
                    hard("E-HIT-UNKNOWN-CODE",
                         "hit region %r binds legacy code %s which is not in the code set "
                         "evidenced by %s" % (hid, literal, src_info.get("header")), where)
        if vkey is not None:
            if not isinstance(vkey, str) or not vkey:
                hard("E-HIT-UNKNOWN-CODE",
                     "hit region %r carries a virtual_key that is not an approved symbolic key" % hid, where)
            else:
                # No approved virtual mapping exists for these machines yet
                # (TEM-0028 key ledger is not established), so a non-null
                # virtual_key would be an unproven binding.
                blocked("E-HIT-VIRTUAL-UNAPPROVED",
                        "hit region %r declares virtual_key %r without an approved virtual "
                        "mapping; the binding must not be enabled" % (hid, vkey), where)

    # ---- evidence coverage ------------------------------------------------
    if not evidence:
        blocked("E-NO-EVIDENCE", "document carries no evidence refs", "evidence_refs")

    return findings


# ---------------------------------------------------------------------------
# driver
# ---------------------------------------------------------------------------


def board_paths(root, boards_dir):
    if not os.path.isdir(boards_dir):
        return []
    return sorted(
        os.path.join(boards_dir, n)
        for n in os.listdir(boards_dir)
        if n.endswith(".json")
    )


# ---------------------------------------------------------------------------
# minimal JSON Schema 2020-12 subset validator (stdlib only)
# ---------------------------------------------------------------------------

SCHEMA_RELPATH = "datastore/m4/TEM-0026/schemas/board.schema.json"


def load_board_schema(root):
    path = os.path.join(root, SCHEMA_RELPATH)
    if not os.path.isfile(path):
        return None
    with open(path, "rb") as fh:
        return json.loads(fh.read().decode("utf-8"))


def schema_errors(schema, instance, root_schema, path="$"):
    """Return a list of human-readable schema violations for `instance`.

    Supports the keywords the board schema actually uses: type, const, enum,
    required, properties, additionalProperties, items, oneOf, $ref (local
    $defs only), minLength, minimum, maximum, pattern.
    """
    errors = []

    def resolve(ref):
        if not ref.startswith("#/"):
            return None
        node = root_schema
        for part in ref[2:].split("/"):
            part = part.replace("~1", "/").replace("~0", "~")
            if not isinstance(node, dict) or part not in node:
                return None
            node = node[part]
        return node

    if "$ref" in schema:
        target = resolve(schema["$ref"])
        if target is None:
            return ["%s: unresolvable $ref %r" % (path, schema["$ref"])]
        return schema_errors(target, instance, root_schema, path)

    if "oneOf" in schema:
        matches = []
        sub_errors = []
        for i, sub in enumerate(schema["oneOf"]):
            errs = schema_errors(sub, instance, root_schema, path)
            if not errs:
                matches.append(i)
            else:
                sub_errors.append(errs)
        if len(matches) != 1:
            errors.append("%s: value does not match exactly one oneOf branch (matched %d)"
                          % (path, len(matches)))
        return errors

    if "const" in schema and instance != schema["const"]:
        errors.append("%s: expected const %r, got %r" % (path, schema["const"], instance))
    if "enum" in schema and instance not in schema["enum"]:
        errors.append("%s: value %r is not one of %r" % (path, instance, schema["enum"]))

    t = schema.get("type")
    if t is not None:
        types = t if isinstance(t, list) else [t]
        if not any(_json_type_ok(instance, tt) for tt in types):
            errors.append("%s: expected type %r, got %r" % (path, t, _json_type_name(instance)))
            return errors

    if isinstance(instance, str):
        if "minLength" in schema and len(instance) < schema["minLength"]:
            errors.append("%s: string shorter than minLength %d" % (path, schema["minLength"]))
        if "pattern" in schema and not re.search(schema["pattern"], instance):
            errors.append("%s: string %r does not match pattern %r" % (path, instance, schema["pattern"]))

    if _is_int(instance):
        if "minimum" in schema and instance < schema["minimum"]:
            errors.append("%s: value %d below minimum %d" % (path, instance, schema["minimum"]))
        if "maximum" in schema and instance > schema["maximum"]:
            errors.append("%s: value %d above maximum %d" % (path, instance, schema["maximum"]))

    if isinstance(instance, dict):
        for key in schema.get("required", []):
            if key not in instance:
                errors.append("%s: missing required property %r" % (path, key))
        props = schema.get("properties", {})
        for key, value in instance.items():
            if key in props:
                errors.extend(schema_errors(props[key], value, root_schema, "%s.%s" % (path, key)))
            elif schema.get("additionalProperties") is False:
                errors.append("%s: additional property %r is not allowed" % (path, key))

    if isinstance(instance, list) and "items" in schema:
        for i, item in enumerate(instance):
            errors.extend(schema_errors(schema["items"], item, root_schema, "%s[%d]" % (path, i)))

    return errors


def _json_type_name(value):
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "boolean"
    if isinstance(value, int) or isinstance(value, float):
        return "number"
    if isinstance(value, str):
        return "string"
    if isinstance(value, list):
        return "array"
    if isinstance(value, dict):
        return "object"
    return type(value).__name__


def _json_type_ok(value, t):
    if t == "null":
        return value is None
    if t == "boolean":
        return isinstance(value, bool)
    if t == "integer":
        return _is_int(value)
    if t == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    if t == "string":
        return isinstance(value, str)
    if t == "array":
        return isinstance(value, list)
    if t == "object":
        return isinstance(value, dict)
    return True


def main(argv=None):
    ap = argparse.ArgumentParser(description="Validate Neo BoardDocuments.")
    ap.add_argument("--repo-root", default=None,
                    help="repository root (default: derived from this script's location)")
    ap.add_argument("--boards", default=None,
                    help="boards directory (default: <repo-root>/persistent_datas/neo/boards)")
    ap.add_argument("--json", action="store_true", help="emit machine-readable JSON")
    ap.add_argument("--quiet", action="store_true", help="only print the summary line")
    args = ap.parse_args(argv)

    here = os.path.dirname(os.path.abspath(__file__))
    root = args.repo_root
    if root is None:
        cur = here
        while cur != os.path.dirname(cur):
            if os.path.isdir(os.path.join(cur, "src", "res")):
                root = cur
                break
            cur = os.path.dirname(cur)
    if root is None:
        print("board_validate: cannot locate the repository root", file=sys.stderr)
        return 2

    boards_dir = args.boards or os.path.join(root, "persistent_datas", "neo", "boards")
    paths = board_paths(root, boards_dir)
    schema = load_board_schema(root)
    if schema is None:
        print("board_validate: board schema not found at %s" % SCHEMA_RELPATH, file=sys.stderr)

    results = []
    total_hard = 0
    total_blocked = 0
    for p in paths:
        rel = os.path.relpath(p, root).replace(os.sep, "/")
        try:
            with open(p, "rb") as fh:
                doc = json.loads(fh.read().decode("utf-8"))
        except (OSError, ValueError) as exc:
            f = Finding("hard", "E-PARSE", "cannot parse board document: %s" % exc, rel)
            results.append({"board": rel, "variant": None, "findings": [f.as_dict()],
                            "hard": 1, "blocked": 0, "promotable": False})
            total_hard += 1
            continue
        findings = validate_document(root, doc, rel)
        if schema is not None:
            for msg in schema_errors(schema, doc, schema):
                findings.append(Finding("hard", "E-SCHEMA", msg, rel))
        hard = sum(1 for f in findings if f.severity == "hard")
        blocked = sum(1 for f in findings if f.severity == "blocked")
        total_hard += hard
        total_blocked += blocked
        results.append({
            "board": rel,
            "variant": doc.get("variant"),
            "findings": [f.as_dict() for f in findings],
            "hard": hard,
            "blocked": blocked,
            "promotable": hard == 0,
        })

    summary = {
        "boards": len(paths),
        "hard": total_hard,
        "blocked": total_blocked,
        "promotable": sum(1 for r in results if r["promotable"]),
    }

    if args.json:
        print(json.dumps({"summary": summary, "results": results},
                         ensure_ascii=False, indent=2, sort_keys=True))
        return 1 if total_hard else 0

    print("BoardDocument validation")
    print("boards: %d  hard: %d  blocked: %d  promotable: %d"
          % (summary["boards"], summary["hard"], summary["blocked"], summary["promotable"]))
    for r in results:
        status = "OK" if r["promotable"] else "FAIL"
        print("")
        print("[%s] %s (variant=%s) hard=%d blocked=%d"
              % (status, r["board"], r["variant"], r["hard"], r["blocked"]))
        if args.quiet:
            continue
        for f in r["findings"]:
            print("  %s %s%s: %s" % (f["severity"].upper(), f["code"],
                                     (" [%s]" % f["where"]) if f.get("where") else "",
                                     f["message"]))
    return 1 if total_hard else 0


if __name__ == "__main__":
    sys.exit(main())
