"""INI argument syntax facts, without defaults/ranges/migration adoption."""

import re

from .canonical import b64, canonical, unb64
from .validate import require


FUNCTION = rb"(?:My)?(?:Get|Write)PrivateProfile(?:Int|Bool|String)"
TOKEN = rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[A-Za-z_]\w*|[^\s]'


def active_conditions(records, path, offset):
    active = []
    for r in records:
        if unb64(r["evidence"]["path_bytes_base64"]) != path or r["evidence"]["byte_start"] >= offset:
            continue
        if r["kind"] == "condition":
            if r["name"] in ("else", "elif"):
                active[-1] = r["id"]
            else:
                active.append(r["id"])
        elif r["kind"] == "pp-directive" and r["name"] == "endif":
            active.pop()
    return active


def extract(inventory, path, clean):
    blob = inventory.snapshot.read(path)
    tokens = list(re.finditer(TOKEN, clean))
    # Only the directive records are needed for conditional applicability.
    directives = [r for r in inventory.records if r["kind"] in ("condition", "pp-directive") and unb64(r["evidence"]["path_bytes_base64"]) == path]
    for at, token in enumerate(tokens[:-1]):
        if not re.fullmatch(FUNCTION, token[0]) or tokens[at+1][0] != b"(":
            continue
        depth, args, start = 1, [], tokens[at+1].end()
        close = None
        for part in tokens[at+2:]:
            if part[0] == b"(":
                depth += 1
            elif part[0] == b")":
                depth -= 1
                if not depth:
                    args.append((start, part.start()))
                    close = part.end()
                    break
            elif part[0] == b"," and depth == 1:
                args.append((start, part.start()))
                start = part.end()
        if close is None:
            inventory.diagnostic("UNSUPPORTED_SYNTAX", [b64(path)], "未閉鎖 INI profile call", "error")
            continue
        conds = active_conditions(directives, path, token.start())
        rid = inventory.add(path, token.start(), close, "ini-profile-call", token[0].decode(),
                            blob[token.start():close], conds,
                            attributes={"interpretation": "call-or-declaration syntax; no execution or migration policy"})
        for ordinal, (start, end) in enumerate(args):
            while start < end and clean[start:start+1].isspace():
                start += 1
            while end > start and clean[end-1:end].isspace():
                end -= 1
            if start == end:
                continue
            role = ("section", "key", "default-or-value")[ordinal] if ordinal < 3 else "extra"
            inventory.add(path, start, end, "ini-argument", role, blob[start:end], conds, [rid],
                          attributes={"argument_index": str(ordinal), "literal_status": "literal" if re.fullmatch(rb'(?:_T\(\s*)?"(?:\\.|[^"\\])*"\s*\)?', clean[start:end]) else "expression"})


def validate_ini(path, blob, rows):
    """Independent character scan of call spans and top-level argument splits."""
    from .validate import oracle_visible
    visible = oracle_visible(blob)
    # Blank quoted strings for discovery, while preserving the original visible
    # stream for the argument scanner. Fake call text in strings is not a call.
    search = re.sub(rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', lambda m: b" "*len(m[0]), visible)
    expected = []
    for match in re.finditer(rb"\b(" + FUNCTION + rb")\s*\(", search):
        pos, depth, quote, escaped = match.end(), 1, None, False
        start, args = pos, []
        while pos < len(visible):
            c = visible[pos]
            if quote:
                if escaped:
                    escaped = False
                elif c == 92:
                    escaped = True
                elif c == quote:
                    quote = None
            elif c in (34, 39):
                quote = c
            elif c == 40:
                depth += 1
            elif c == 41:
                depth -= 1
                if depth == 0:
                    args.append((start, pos))
                    break
            elif c == 44 and depth == 1:
                args.append((start, pos))
                start = pos + 1
            pos += 1
        require(depth == 0, "UNSUPPORTED_SYNTAX", "INI argument oracle")
        expected.append((match.start(1), pos+1, match[1].decode(), args))
    actual = [r for r in rows if r["kind"] == "ini-profile-call"]
    require(len(actual) == len(expected), "MULTIPLICITY_MISMATCH", "INI call-or-declaration")
    for rec, (start, end, name, args) in zip(actual, expected):
        require((rec["evidence"]["byte_start"], rec["evidence"]["byte_end"], rec["name"], unb64(rec["value_bytes_base64"])) == (start, end, name, blob[start:end]), "DECLARATION_MISMATCH", rec["id"])
        # Independently use the directive span records (already verified) for
        # the current branch stack; this is syntactic applicability only.
        conds = active_conditions(rows, unb64(path), start)
        require(rec["condition_ids"] == conds, "CONDITION_MISMATCH", rec["id"])
        expected_args = []
        for i, (a, b) in enumerate(args):
            while a < b and visible[a:a+1].isspace():
                a += 1
            while b > a and visible[b-1:b].isspace():
                b -= 1
            if a == b:
                continue
            role = ("section", "key", "default-or-value")[i] if i < 3 else "extra"
            status = "literal" if re.fullmatch(rb'(?:_T\(\s*)?"(?:\\.|[^"\\])*"\s*\)?', visible[a:b]) else "expression"
            expected_args.append([a, b, role, b64(blob[a:b]), {"argument_index": str(i), "literal_status": status}, conds])
        actual_args = [[r["evidence"]["byte_start"], r["evidence"]["byte_end"], r["name"], r["value_bytes_base64"], r["attributes"], r["condition_ids"]] for r in rows if r["kind"] == "ini-argument" and r["parent_ids"] == [rec["id"]]]
        require(sorted(map(canonical, actual_args)) == sorted(map(canonical, expected_args)), "MULTIPLICITY_MISMATCH", "INI argument tuples")
