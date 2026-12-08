"""Typed *syntax* occurrences. No preprocessing, aliasing, or owner inference.

The supported languages deliberately stop below product semantics. Opaque ranges
and unsupported constructs remain visible and prevent completeness claims.
"""

import re
from xml.parsers import expat

from .canonical import Refusal, b64, identity
from .source import resolve


def mask_comments(data, style="c"):
    """Keep byte offsets and line breaks; quoted strings remain intact."""
    out = bytearray(data)
    i = 0
    while i < len(data):
        bracket_argument = re.match(rb"\[(=*)\[", data[i:]) if style == "cmake" and data[i:i+1] == b"[" else None
        if bracket_argument:
            close = b"]" + bracket_argument[1] + b"]"
            end = data.find(close, i + bracket_argument.end())
            if end < 0:
                raise Refusal("UNSUPPORTED_SYNTAX", "unclosed CMake bracket argument")
            i = end + len(close)
        elif data[i:i+1] in ((b'"', b"'") if style == "c" else (b'"',)):
            quote = data[i]
            i += 1
            while i < len(data):
                if data[i] == 92:
                    i += 2
                elif data[i] == quote:
                    i += 1
                    break
                else:
                    i += 1
        elif style == "cmake" and data[i:i+1] == b"#":
            bracket = re.match(rb"#\[(=*)\[", data[i:])
            if bracket:
                close = b"]" + bracket[1] + b"]"
                end = data.find(close, i + bracket.end())
                if end < 0:
                    raise Refusal("UNSUPPORTED_SYNTAX", "unclosed CMake bracket comment")
                end += len(close)
            else:
                end = data.find(b"\n", i)
                if end < 0:
                    end = len(data)
            for j in range(i, end):
                if out[j] not in (10, 13):
                    out[j] = 32
            i = end
        elif style == "c" and data[i:i+2] in (b"//", b"/*"):
            if data[i:i+2] == b"//":
                end = data.find(b"\n", i)
                while end >= 0 and data[i:end].rstrip(b"\r").endswith(b"\\"):
                    end = data.find(b"\n", end + 1)
                if end < 0:
                    end = len(data)
            else:
                end = data.find(b"*/", i + 2)
                if end < 0:
                    raise Refusal("UNSUPPORTED_SYNTAX", "unclosed block comment")
                end += 2
            for j in range(i, end):
                if out[j] not in (10, 13):
                    out[j] = 32
            i = end
        else:
            i += 1
    return bytes(out)


class Inventory:
    def __init__(self, snapshot):
        self.snapshot = snapshot
        self.records = []
        self.diagnostics = []
        self.coverage = []

    def diagnostic(self, code, subjects, detail, severity="warning"):
        self.diagnostics.append({"code": code, "subjects": subjects, "detail": detail, "severity": severity})

    def add(self, path, start, end, kind, name=None, value=b"", conditions=(), parents=(), prior=(), attributes=None, target=None, resolution="not_applicable"):
        entry = self.snapshot.entries[path]
        data = self.snapshot.read(path)
        ordinal = start  # unique byte occurrence within a kind, never a deduplicated symbol
        key = [b64(path), start, kind, ordinal]
        rec = {"id": identity(kind, key), "key": key, "kind": kind, "name": name,
               "value_bytes_base64": b64(value), "attributes": attributes or {},
               "condition_ids": list(conditions), "parent_ids": list(parents), "branch_prior_ids": list(prior),
               "target_path_bytes_base64": target, "resolution": resolution,
               "semantic_owner": "unknown", "approval_ref": None,
               "evidence": {"path_bytes_base64": b64(path), "blob_oid": entry["blob_oid"],
                            "sha256": entry["sha256"], "byte_start": start, "byte_end": end,
                            "line_start": data.count(b"\n", 0, start) + 1,
                            "line_end": data.count(b"\n", 0, max(start, end - 1)) + 1,
                            "occurrence": ordinal, "raw_bytes_base64": b64(data[start:end])}}
        self.records.append(rec)
        if resolution != "not_applicable" and resolution != "resolved_static":
            self.diagnostic(resolution.upper(), [rec["id"]], "参照を保持。実体・実効条件を推測しない。")
        return rec["id"]

    def reference(self, path, start, end, kind, literal, conditions=(), parents=(), windows=False, attributes=None):
        target, state = resolve(self.snapshot, path, literal, windows)
        return self.add(path, start, end, kind, value=literal, conditions=conditions,
                        parents=parents, target=target, resolution=state, attributes=attributes)

    def cpp(self, path, rc=False):
        data = self.snapshot.read(path)
        clean = mask_comments(data)
        stack = []
        offset = 0
        lines = clean.splitlines(keepends=True)
        i = 0
        while i < len(lines):
            line = lines[i]
            start = offset
            offset += len(line)
            i += 1
            while lines[i-1].rstrip(b"\r\n").endswith(b"\\") and i < len(lines):
                line += lines[i]
                offset += len(lines[i])
                i += 1
            normalized = re.sub(rb"\\\r?\n", b" ", line)
            conds = [level["active"] for level in stack]
            directive = re.match(rb"\s*#\s*([A-Za-z_]\w*)\b(.*)", normalized, re.S)
            if directive:
                name = directive[1].decode("ascii")
                value = directive[2].strip()
                if name in ("if", "ifdef", "ifndef"):
                    rid = self.add(path, start, offset, "condition", name, value, conds)
                    stack.append({"active": rid, "branches": [rid], "else": False})
                elif name in ("elif", "else"):
                    if not stack or stack[-1]["else"]:
                        raise Refusal("UNSUPPORTED_SYNTAX", f"unmatched/late {name}: {path!r}:{start}")
                    level = stack[-1]
                    rid = self.add(path, start, offset, "condition", name, value, conds[:-1], prior=level["branches"])
                    level["active"] = rid
                    level["branches"].append(rid)
                    level["else"] = name == "else"
                elif name == "endif":
                    if not stack:
                        raise Refusal("UNSUPPORTED_SYNTAX", f"unmatched endif: {path!r}:{start}")
                    self.add(path, start, offset, "pp-directive", name, value, conds)
                    stack.pop()
                elif name == "define":
                    definition = re.match(rb"([A-Za-z_]\w*)(.*)", value, re.S)
                    if not definition:
                        raise Refusal("UNSUPPORTED_SYNTAX", "malformed define")
                    self.add(path, start, offset, "macro-definition", definition[1].decode("ascii"),
                             definition[2].strip(), conds,
                             attributes={"function_like": "yes" if definition[2].startswith(b"(") else "no"})
                elif name == "include":
                    include = re.fullmatch(rb'"([^"\n]+)"', value)
                    if include:
                        self.reference(path, start, offset, "include", include[1], conds)
                    else:
                        self.add(path, start, offset, "include", value=value, conditions=conds, resolution="external_unresolved")
                else:
                    self.add(path, start, offset, "pp-directive", name, value, conds)
            elif rc:
                asset = re.match(rb'\s*([A-Za-z_]\w*|\d+)\s+(ICON|BITMAP|IMAGE)\s+(?:DISCARDABLE\s+)?"([^"\r\n]+)"\s*$', normalized)
                if asset:
                    self.reference(path, start, offset, "rc-asset", asset[3], conds, windows=True,
                                   attributes={"symbol": asset[1].decode("ascii"), "resource_kind": asset[2].decode("ascii")})
                elif normalized.strip():
                    self.add(path, start, offset, "rc-opaque", value=data[start:offset], conditions=conds)
            elif path in (b"src/config.h", b"src/config.cpp"):
                field = re.fullmatch(rb"\s*([A-Za-z_]\w*)\s+([A-Za-z_]\w*)\s*((?:\[[^;]+\])*)\s*;\s*", normalized)
                if field and path.endswith(b".h"):
                    self.add(path, start, offset, "config-field-syntax", field[2].decode("ascii"),
                             field[3], conds, attributes={"cpp_type": field[1].decode("ascii")})
                # This is an occurrence, not a default/load/save ownership join.
                # String literals are blanked to avoid quoted 'config.fake' traps.
                searchable = re.sub(rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', lambda m: b" " * len(m[0]), normalized)
                for access in re.finditer(rb"\bconfig\s*\.\s*([A-Za-z_]\w*)", searchable):
                    self.add(path, start + access.start(), start + access.end(), "config-access", access[1].decode("ascii"),
                             data[start:offset], conds,
                             attributes={"interpretation": "syntax-only; default/load/save/range/migration unresolved"})
        if stack:
            raise Refusal("UNSUPPORTED_SYNTAX", f"unclosed preprocessor condition: {path!r}")
        if path == b"src/config.cpp":
            from .ini_facts import extract
            extract(self, path, clean)
        self.snapshot.entries[path]["encoding_status"] = "opaque-bytes-ascii-syntax-only"

    def xml(self, path):
        data = self.snapshot.read(path)
        parser = expat.ParserCreate(namespace_separator="}")
        stack = []

        def tag_end(start):
            quote = None
            for i in range(start, len(data)):
                c = data[i]
                if quote:
                    if c == quote:
                        quote = None
                elif c in (34, 39):
                    quote = c
                elif c == 62:
                    return i + 1
            raise Refusal("UNSUPPORTED_SYNTAX", "unterminated XML tag")

        def start(tag, attrs):
            name = tag.rsplit("}", 1)[-1]
            at = parser.CurrentByteIndex
            attrs = {k.rsplit("}", 1)[-1]: v for k, v in attrs.items()}
            conditions = [x["id"] for x in stack if "Condition" in x["attrs"]]
            rid = self.add(path, at, tag_end(at), "xml-node", name, conditions=conditions,
                           parents=[x["id"] for x in stack], attributes=attrs)
            if "Condition" in attrs:
                conditions.append(rid)
            if name in ("ClCompile", "ClInclude", "ResourceCompile", "Image", "Import", "ProjectReference"):
                for key in ("Include", "Exclude", "Remove", "Update", "Project"):
                    if key in attrs:
                        self.reference(path, at, tag_end(at), "xml-reference-" + key, attrs[key].encode("utf-8"),
                                       conditions, [rid], True, {"item_kind": name})
            stack.append({"id": rid, "name": name, "attrs": attrs, "text": [], "text_start": None})

        def text(value):
            if stack:
                level = stack[-1]
                level["text"].append(value)
                if value.strip() and level["text_start"] is None:
                    level["text_start"] = parser.CurrentByteIndex

        def end(tag):
            level = stack.pop()
            value = "".join(level["text"]).strip()
            if value:
                conditions = [x["id"] for x in stack + [level] if "Condition" in x["attrs"]]
                at = level["text_start"]
                self.add(path, at, parser.CurrentByteIndex, "xml-text", level["name"], value.encode("utf-8"),
                         conditions, [level["id"]])

        def doctype(*args):
            raise Refusal("UNSUPPORTED_SYNTAX", "XML DTD/entity expansion forbidden")

        parser.StartElementHandler, parser.EndElementHandler = start, end
        parser.CharacterDataHandler = text
        parser.StartDoctypeDeclHandler = doctype
        parser.ExternalEntityRefHandler = lambda *args: 0
        try:
            parser.Parse(data, True)
        except expat.ExpatError as exc:
            raise Refusal("UNSUPPORTED_SYNTAX", f"{path!r}: {exc}") from exc
        self.snapshot.entries[path]["encoding_status"] = "xml-declaration-strict"

    def cmake(self, path):
        data = self.snapshot.read(path)
        data.decode("utf-8", "strict")
        clean = mask_comments(data, "cmake")
        pos, stack = 0, []
        # Argument lexer understands bracket/quoted/unquoted forms and nested
        # parentheses. Values remain unevaluated; functions/GLOB are diagnosed.
        while pos < len(clean):
            command = re.match(rb"\s*([A-Za-z_]\w*)\s*\(", clean[pos:])
            if not command:
                if clean[pos:].strip():
                    self.diagnostic("UNSUPPORTED_SYNTAX", [b64(path)], f"CMake offset {pos}", "error")
                break
            start = pos + len(command[0]) - len(command[0].lstrip())
            name = command[1].decode("ascii").lower()
            cursor = pos + command.end()
            args, depth = [], 1
            while cursor < len(clean) and depth:
                if clean[cursor:cursor+1].isspace():
                    cursor += 1
                    continue
                at = cursor
                bracket = re.match(rb"\[(=*)\[", clean[cursor:])
                if bracket:
                    close = b"]" + bracket[1] + b"]"
                    last = clean.find(close, cursor + bracket.end())
                    if last < 0:
                        raise Refusal("UNSUPPORTED_SYNTAX", "unclosed CMake bracket argument")
                    value = clean[cursor + bracket.end():last]
                    cursor = last + len(close)
                elif clean[cursor:cursor+1] == b'"':
                    cursor += 1
                    while cursor < len(clean) and clean[cursor] != 34:
                        cursor += 2 if clean[cursor] == 92 else 1
                    if cursor >= len(clean):
                        raise Refusal("UNSUPPORTED_SYNTAX", "unclosed CMake quote")
                    cursor += 1
                    value = clean[at+1:cursor-1]
                elif clean[cursor:cursor+1] in (b"(", b")"):
                    depth += 1 if clean[cursor] == 40 else -1
                    value = clean[cursor:cursor+1]
                    cursor += 1
                    if not depth:
                        break
                else:
                    while cursor < len(clean) and not clean[cursor:cursor+1].isspace() and clean[cursor] not in (40, 41):
                        cursor += 2 if clean[cursor] == 92 else 1
                    value = clean[at:cursor]
                args.append((at, cursor, value))
            if depth:
                raise Refusal("UNSUPPORTED_SYNTAX", "unclosed CMake command")
            conds = [s["active"] for s in stack]
            if name in ("elseif", "else"):
                if not stack or stack[-1]["else"]:
                    raise Refusal("UNSUPPORTED_SYNTAX", "unmatched/late CMake branch")
                level = stack[-1]
                rid = self.add(path, start, cursor, "cmake-command", name, clean[pos+command.end():cursor-1],
                               conds[:-1], prior=level["branches"])
                level["branches"].append(rid)
                level["active"], level["else"] = rid, name == "else"
            else:
                rid = self.add(path, start, cursor, "cmake-command", name, clean[pos+command.end():cursor-1], conds)
                if name == "if":
                    stack.append({"active": rid, "branches": [rid], "else": False})
                elif name == "endif":
                    if not stack:
                        raise Refusal("UNSUPPORTED_SYNTAX", "unmatched CMake endif")
                    stack.pop()
            conds = [s["active"] for s in stack]
            for ordinal, (at, last, value) in enumerate(args):
                self.add(path, at, last, "cmake-argument", name, value, conds, [rid],
                         attributes={"argument_index": str(ordinal)})
                if name == "include" and ordinal == 0 or value.startswith(b"../"):
                    kind = "cmake-include" if name == "include" else "cmake-source-reference"
                    self.reference(path, at, last, kind, value, conds, [rid],
                                   attributes={"command": name, "list_role": "HEADER" if name == "set" and args and args[0][2] == b"HEADER" else "SOURCE"})
            if name in ("function", "macro", "foreach", "while", "execute_process", "add_custom_command", "add_custom_target", "file", "aux_source_directory"):
                self.diagnostic("UNSUPPORTED_SYNTAX", [rid], "動的 CMake。実行・展開していない。", "error")
            pos = cursor
        if stack:
            raise Refusal("UNSUPPORTED_SYNTAX", "unclosed CMake conditional")
        self.snapshot.entries[path]["encoding_status"] = "utf-8-strict"

    def gradle(self, path):
        data = self.snapshot.read(path)
        data.decode("utf-8", "strict")
        clean = mask_comments(data)
        tokens = list(re.finditer(rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[A-Za-z_$][\w$]*|[^\s]', clean))
        stack, previous = [], None
        for token in tokens:
            value = token[0]
            if value == b"{":
                name = previous[0].decode("ascii") if previous is not None and re.fullmatch(rb"[A-Za-z_]\w*", previous[0]) else None
                rid = self.add(path, token.start(), token.end(), "gradle-block", name, parents=stack)
                stack.append(rid)
            elif value == b"}":
                if not stack:
                    raise Refusal("UNSUPPORTED_SYNTAX", "unmatched Gradle brace")
                self.add(path, token.start(), token.end(), "gradle-block-end", parents=stack)
                stack.pop()
            else:
                self.add(path, token.start(), token.end(), "gradle-token", value=value, parents=stack)
            previous = token
        if stack:
            raise Refusal("UNSUPPORTED_SYNTAX", "unclosed Gradle block")
        self.diagnostic("GRADLE_SEMANTICS_UNEVALUATED", [b64(path)], "字句・blockのみ。Groovy/Gradle評価器ではない。")
        self.snapshot.entries[path]["encoding_status"] = "utf-8-strict"

    def run(self):
        for path in sorted(self.snapshot.entries):
            entry = self.snapshot.entries[path]
            role = entry["parser"]
            if role == "opaque":
                if "build-candidate" in entry["categories"]:
                    self.diagnostic("UNSUPPORTED_ADDITION", [b64(path)], "発見済みbuild候補。専用parser/除外profile未承認。", "error")
                continue
            before = len(self.records)
            try:
                if role == "xml":
                    self.xml(path)
                elif role == "cmake":
                    self.cmake(path)
                elif role == "gradle":
                    self.gradle(path)
                else:
                    self.cpp(path, role == "rc")
            except (Refusal, UnicodeError) as exc:
                self.diagnostic("UNSUPPORTED_SYNTAX", [b64(path)], str(exc), "error")
            self.coverage.append({"path_bytes_base64": b64(path), "parser": role,
                                  "record_count": len(self.records) - before})
        # Repeated definitions are preserved, including alternative branches.
        definitions = {}
        for rec in self.records:
            if rec["kind"] == "macro-definition":
                key = (rec["evidence"]["path_bytes_base64"], rec["name"])
                definitions.setdefault(key, []).append(rec)
        for rows in definitions.values():
            if len(rows) > 1:
                code = "DEFINITION_CONFLICT" if len({r["value_bytes_base64"] for r in rows}) > 1 else "DUPLICATE_DEFINITION"
                self.diagnostic(code, [r["id"] for r in rows], "条件枝を保持。相互排他性・所有分類は未判定。")
        folded = {}
        for path in self.snapshot.entries:
            folded.setdefault(path.lower(), []).append(path)
        for paths in folded.values():
            if len(paths) > 1:
                self.diagnostic("CASE_COLLISION", [b64(p) for p in paths], "ASCII path folding collision。統合しない。")
        from .canonical import unb64
        self.records.sort(key=lambda r: (unb64(r["evidence"]["path_bytes_base64"]), r["evidence"]["byte_start"], r["kind"]))
        self.diagnostics.sort(key=lambda d: (d["code"], d["subjects"]))
        return self
