"""Independent tree/XML and raw-evidence checks, separate from extraction.

This validates the foundation syntax inventory. Full Gradle/CMake semantics and
the complete M2 registry projections are deliberately not certified here.
"""

import hashlib
import io
import re
import subprocess
from collections import Counter, defaultdict
from pathlib import Path
from xml.etree import ElementTree

from .canonical import Refusal, b64, canonical, identity, sha, unb64


def require(ok, code, detail):
    if not ok:
        raise Refusal(code, detail, 10)


def validate_schema(bundle):
    try:
        from jsonschema import Draft202012Validator
    except ImportError as exc:
        raise Refusal("VALIDATOR_UNAVAILABLE", "install tools/neocscp/requirements.txt") from exc
    from .canonical import strict_load
    schema = strict_load((Path(__file__).parent / "schemas/foundation.schema.json").read_bytes())
    Draft202012Validator.check_schema(schema)
    errors = sorted(Draft202012Validator(schema).iter_errors(bundle), key=lambda e: str(e.path))
    if errors:
        err = errors[0]
        raise Refusal("SCHEMA_MISMATCH", f"{list(err.path)}: {err.message}", 10)


def check_tree(root, manifest):
    """Re-enumerate independently, rather than trusting a generator manifest."""
    commit = manifest["source_commit"]
    oid_size = 40 if manifest["object_format"] == "sha1" else 64
    require(re.fullmatch("[0-9a-f]{" + str(oid_size) + "}", commit) is not None, "BAD_OID", "source commit")
    def call(*args, data=None):
        try:
            return subprocess.run(["git", "-C", str(root), *args], check=True, input=data,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout
        except subprocess.CalledProcessError as exc:
            raise Refusal("INPUT_UNAVAILABLE", exc.stderr.decode("utf-8", "replace")) from exc
    raw = call("ls-tree", "--full-tree", "-r", "-t", "-z", commit)
    actual = {}
    for item in raw.split(b"\0"):
        if item:
            mode_type_oid, path = item.split(b"\t", 1)
            mode, kind, oid = mode_type_oid.decode("ascii").split()
            actual[b64(path)] = (mode, kind, oid)
    expected = {e["path_bytes_base64"]: (e["mode"], e["kind"], e["blob_oid"]) for e in manifest["entries"]}
    require(len(expected) == len(manifest["entries"]), "DUPLICATE_ID", "manifest path")
    require(actual == expected, "DISCOVERY_MISMATCH", str({"missing": sorted(actual.keys() - expected.keys()), "invented": sorted(expected.keys() - actual.keys())}))
    require(call("rev-parse", commit + "^{tree}").strip().decode() == manifest["source_tree"], "BAD_OID", "source tree")
    fmt = call("rev-parse", "--show-object-format").strip().decode()
    require(fmt == manifest["object_format"], "BAD_OID", "object format")
    entries = {e["path_bytes_base64"]: e for e in manifest["entries"]}
    oids = sorted({oid for _, kind, oid in actual.values() if kind == "blob"})
    stream = io.BytesIO(call("cat-file", "--batch", data="".join(o + "\n" for o in oids).encode()))
    blobs = {}
    for oid in oids:
        got, kind, size = stream.readline().split()
        size = int(size)
        blob = stream.read(size)
        require(stream.read(1) == b"\n" and got.decode() == oid and kind == b"blob" and len(blob) == size, "BAD_OID", oid)
        require(hashlib.new(fmt, b"blob " + str(size).encode() + b"\0" + blob).hexdigest() == oid, "BAD_OID", oid)
        blobs[oid] = blob
    require(stream.read() == b"", "BAD_OID", "trailing blob batch bytes")
    for path, entry in entries.items():
        rawpath = unb64(path)
        low = rawpath.lower()
        components = low.split(b"/")
        categories = []
        if low.endswith((b".vcxproj", b".vcproj", b".props", b".targets", b".gradle", b".gradle.kts")) or components[-1] == b"cmakelists.txt" or rawpath.startswith(b"androidstudio/app/src/main/cpp/") and low.endswith(b".txt") or b"buildbatch" in components and low.endswith(b".csv"):
            categories.append("build-candidate")
        if b"res" in components:
            categories.append("resource-tree")
        if low.endswith((b".rc", b".ico")):
            categories.append("resource-file")
        if low.endswith(b".cpp") and (b"menu" in components[-1] or b"menu" in components[:-1]):
            categories.append("menu-candidate")
        if rawpath in (b"src/config.cpp", b"src/config.h", b"src/vm/vm.h", b"src/res/resource.h", b"src/Android/menu/BaseMenu.h", b"src/win32/winmain.cpp"):
            categories.append("content-anchor")
        role = "opaque"
        if entry["mode"] in ("100644", "100755"):
            if re.fullmatch(rb"(?:vc\+\+2017|tool/any2d88)/[^/]+\.vcxproj", rawpath):
                role = "xml"
            elif rawpath == b"androidstudio/app/build.gradle":
                role = "gradle"
            elif rawpath.startswith(b"androidstudio/app/src/main/cpp/") and rawpath.endswith(b".txt"):
                role = "cmake"
            elif rawpath in (b"src/config.cpp", b"src/config.h", b"src/res/resource.h", b"src/vm/vm.h"):
                role = "cpp"
            elif rawpath.startswith(b"src/vm/") and rawpath.endswith(b".h"):
                role = "cpp-header"
            elif rawpath.endswith(b".rc"):
                role = "rc"
        require(role == entry["parser"] and sorted(categories) == entry["categories"], "CLASSIFICATION_MISMATCH", path)
        if entry["kind"] == "blob":
            blob = blobs[entry["blob_oid"]]
            require(sha(blob) == entry["sha256"] and len(blob) == entry["byte_size"], "BAD_HASH", path)
        else:
            require(entry["sha256"] is None and entry["byte_size"] is None, "BAD_HASH", path)
    rows = sorted(entries.values(), key=lambda e: unb64(e["path_bytes_base64"]))
    require(rows == manifest["entries"], "ORDER_MISMATCH", "manifest raw path order")
    discovery = [{k: e[k] for k in ("path_bytes_base64", "mode", "kind", "blob_oid")} for e in rows]
    require(sha(canonical(discovery)) == manifest["discovery_digest"], "BAD_HASH", "discovery digest")
    declared = [e for e in rows if e["parser"] != "opaque" or e["categories"]]
    require(sha(canonical(declared)) == manifest["declared_input_digest"], "BAD_HASH", "declared digest")
    return entries, blobs


def check_xml(path, blob, records, index):
    """ElementTree vs generator Expat. Exact node/text/ref occurrence sequence."""
    if b"<!DOCTYPE" in blob:
        raise Refusal("UNSUPPORTED_SYNTAX", "DTD is not accepted")
    try:
        tree = ElementTree.fromstring(blob)
    except ElementTree.ParseError as exc:
        raise Refusal("UNSUPPORTED_SYNTAX", str(exc)) from exc
    expected, texts, references = [], [], []

    def visit(node, parents, conditions):
        name = node.tag.rsplit("}", 1)[-1]
        attrs = {k.rsplit("}", 1)[-1]: v for k, v in node.attrib.items()}
        at = len(expected)
        expected.append((name, attrs, list(parents), list(conditions)))
        active = conditions + ([at] if "Condition" in attrs else [])
        if name in ("ClCompile", "ClInclude", "ResourceCompile", "Image", "Import", "ProjectReference"):
            for key in ("Include", "Exclude", "Remove", "Update", "Project"):
                if key in attrs:
                    references.append((at, key, attrs[key], name, active))
        # Expat reports only direct text for each node; child tails are direct.
        text = ((node.text or "") + "".join(c.tail or "" for c in node)).strip()
        for child in node:
            visit(child, parents + [at], active)
        if text:
            texts.append((at, name, text, active))

    visit(tree, [], [])
    nodes = sorted((r for r in records if r["kind"] == "xml-node"), key=lambda r: r["evidence"]["byte_start"])
    ids = {r["id"]: i for i, r in enumerate(nodes)}
    actual = [(r["name"], r["attributes"], [ids.get(p, -1) for p in r["parent_ids"]],
               [ids.get(p, -1) for p in r["condition_ids"]]) for r in nodes]
    require(actual == expected, "DECLARATION_MISMATCH", f"XML node tuple/order: {path}")
    def text_tuple(r):
        return (ids.get(r["parent_ids"][0], -1), r["name"], unb64(r["value_bytes_base64"]).decode("utf-8"),
                [ids.get(p, -1) for p in r["condition_ids"]])
    require(Counter(canonical(list(t)) for t in texts) == Counter(canonical(list(text_tuple(r))) for r in records if r["kind"] == "xml-text"), "MULTIPLICITY_MISMATCH", f"XML text: {path}")
    actual_refs = []
    for rec in records:
        if rec["kind"].startswith("xml-reference-"):
            actual_refs.append((ids.get(rec["parent_ids"][0], -1), rec["kind"][14:],
                                unb64(rec["value_bytes_base64"]).decode("utf-8"), rec["attributes"]["item_kind"],
                                [ids.get(p, -1) for p in rec["condition_ids"]]))
    require(Counter(canonical(list(t)) for t in actual_refs) == Counter(canonical(list(t)) for t in references), "MULTIPLICITY_MISMATCH", f"XML ref: {path}")


def oracle_visible(blob):
    """Independent character-state scanner, used for directive exactness.

    Unlike extraction, this scanner collects visible lines with comment/quote
    state across characters. It retains strings, blanks comments, and keeps
    source offsets. Logical lines are joined only after this pass.
    """
    visible = bytearray(blob)
    state, escaped, i = "code", False, 0
    while i < len(blob):
        c = blob[i]
        following = blob[i:i+2]
        if state == "block":
            if following == b"*/":
                visible[i:i+2] = b"  "
                i += 2
                state = "code"
                continue
            if c not in (10, 13):
                visible[i] = 32
        elif state == "line":
            if c == 10:
                prior = i - 2 if i and blob[i-1] == 13 else i - 1
                if prior < 0 or blob[prior] != 92:
                    state = "code"
            elif c != 13:
                visible[i] = 32
        elif state in ("single", "double"):
            if escaped:
                escaped = False
            elif c == 92:
                escaped = True
            elif c == (39 if state == "single" else 34):
                state = "code"
        elif following in (b"//", b"/*"):
            state = "line" if following == b"//" else "block"
            visible[i:i+2] = b"  "
            i += 2
            continue
        elif c in (34, 39):
            state = "double" if c == 34 else "single"
        i += 1
    return bytes(visible)


def oracle_directives(blob):
    visible = oracle_visible(blob)
    rows, pos = [], 0
    line_start = 0
    for line in bytes(visible).splitlines(keepends=True):
        pos += len(line)
        if line.rstrip(b"\r\n").endswith(b"\\"):
            continue
        value = bytes(visible[line_start:pos])
        value = value.replace(b"\\\r\n", b" ").replace(b"\\\n", b" ")
        match = re.fullmatch(rb"\s*#\s*([A-Za-z_]\w*)\b(.*)", value, re.S)
        if match:
            rows.append((line_start, pos, match[1].decode(), match[2].strip()))
        line_start = pos
    return rows


def language_tokens(blob, language):
    """Token-first oracle: comments are tokens, unlike extraction masking."""
    if language == "cmake":
        pattern = rb'(?P<comment>\#\[(?P<ceq>=*)\[.*?\](?P=ceq)\]|\#[^\n]*)|(?P<bracket>\[(?P<eq>=*)\[.*?\](?P=eq)\])|(?P<quoted>"(?:\\.|[^"\\])*")|(?P<word>(?:\\.|[^\s()"#])+)|(?P<punct>[()])'
    else:
        pattern = rb'(?P<comment>//[^\n]*|/\*.*?\*/)|(?P<quoted>"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\')|(?P<word>[A-Za-z_$][\w$]*)|(?P<punct>[^\s])'
    tokens = []
    visible = bytearray(blob)
    cursor = 0
    for match in re.finditer(pattern, blob, re.S):
        require(not blob[cursor:match.start()].strip(), "UNSUPPORTED_SYNTAX", f"{language} oracle gap {cursor}")
        cursor = match.end()
        if match.group("comment") is not None:
            for at in range(match.start(), match.end()):
                if visible[at] not in (10, 13):
                    visible[at] = 32
            continue
        value = match[0]
        if match.group("quoted") is not None:
            value = value[1:-1]
        elif language == "cmake" and match.group("bracket") is not None:
            prefix = 2 + len(match.group("eq"))
            value = value[prefix:-prefix]
        tokens.append((match.start(), match.end(), match[0], value))
    require(not blob[cursor:].strip(), "UNSUPPORTED_SYNTAX", f"{language} oracle trailing gap")
    return tokens, bytes(visible)


def check_gradle(path, blob, rows):
    tokens, _ = language_tokens(blob, "gradle")
    actual = sorted(rows, key=lambda r: r["evidence"]["byte_start"])
    require(len(actual) == len(tokens), "MULTIPLICITY_MISMATCH", f"Gradle tokens: {path}")
    stack, previous = [], None
    for rec, (start, end, raw, value) in zip(actual, tokens):
        require((rec["evidence"]["byte_start"], rec["evidence"]["byte_end"], rec["parent_ids"]) == (start, end, stack), "DECLARATION_MISMATCH", rec["id"])
        if raw == b"{":
            name = previous.decode() if previous and re.fullmatch(rb"[A-Za-z_]\w*", previous) else None
            require(rec["kind"] == "gradle-block" and rec["name"] == name, "DECLARATION_MISMATCH", rec["id"])
            stack.append(rec["id"])
        elif raw == b"}":
            require(rec["kind"] == "gradle-block-end" and bool(stack), "DECLARATION_MISMATCH", rec["id"])
            stack.pop()
        else:
            require(rec["kind"] == "gradle-token" and unb64(rec["value_bytes_base64"]) == raw, "DECLARATION_MISMATCH", rec["id"])
        previous = raw
    require(not stack, "DECLARATION_MISMATCH", "Gradle unclosed block")


def check_cmake(path, blob, rows):
    tokens, visible = language_tokens(blob, "cmake")
    commands = sorted((r for r in rows if r["kind"] == "cmake-command"), key=lambda r: r["evidence"]["byte_start"])
    arg_rows = defaultdict(list)
    ref_rows = defaultdict(list)
    for rec in rows:
        if rec["kind"] == "cmake-argument":
            arg_rows[rec["parent_ids"][0]].append(rec)
        elif rec["kind"] in ("cmake-include", "cmake-source-reference"):
            ref_rows[rec["parent_ids"][0]].append(rec)
    pos, stack, ncommand = 0, [], 0
    while pos < len(tokens):
        first = tokens[pos]
        require(pos + 1 < len(tokens) and re.fullmatch(rb"[A-Za-z_]\w*", first[2]) and tokens[pos+1][2] == b"(", "UNSUPPORTED_SYNTAX", f"CMake command oracle {first}")
        require(ncommand < len(commands), "MISSING_ENTITY", f"CMake command {path}:{first[0]}")
        r = commands[ncommand]
        ncommand += 1
        name = first[2].decode().lower()
        open_end = tokens[pos+1][1]
        pos += 2
        depth, args = 1, []
        while pos < len(tokens):
            token = tokens[pos]
            pos += 1
            if token[2] == b"(":
                depth += 1
            elif token[2] == b")":
                depth -= 1
            if not depth:
                close = token
                break
            args.append(token)
        require(depth == 0, "UNSUPPORTED_SYNTAX", "CMake unclosed command")
        active = [s["active"] for s in stack]
        if name in ("else", "elseif"):
            require(bool(stack), "CONDITION_MISMATCH", "CMake branch")
            require(r["condition_ids"] == active[:-1] and r["branch_prior_ids"] == stack[-1]["branches"], "CONDITION_MISMATCH", r["id"])
            stack[-1]["branches"].append(r["id"])
            stack[-1]["active"] = r["id"]
        else:
            require(r["condition_ids"] == active and not r["branch_prior_ids"], "CONDITION_MISMATCH", r["id"])
            if name == "if":
                stack.append({"active": r["id"], "branches": [r["id"]]})
            elif name == "endif":
                require(bool(stack), "CONDITION_MISMATCH", "CMake endif")
                stack.pop()
        require((r["name"], r["evidence"]["byte_start"], r["evidence"]["byte_end"], unb64(r["value_bytes_base64"])) == (name, first[0], close[1], visible[open_end:close[0]]), "DECLARATION_MISMATCH", r["id"])
        actual = sorted(arg_rows[r["id"]], key=lambda a: a["evidence"]["byte_start"])
        require(len(actual) == len(args), "MULTIPLICITY_MISMATCH", f"CMake arguments {r['id']}")
        active = [s["active"] for s in stack]
        expected_refs = []
        for ordinal, (ar, token) in enumerate(zip(actual, args)):
            require((ar["evidence"]["byte_start"], ar["evidence"]["byte_end"], unb64(ar["value_bytes_base64"]), ar["attributes"], ar["condition_ids"]) == (token[0], token[1], token[3], {"argument_index": str(ordinal)}, active), "DECLARATION_MISMATCH", ar["id"])
            if name == "include" and ordinal == 0 or token[3].startswith(b"../"):
                expected_refs.append([token[0], token[1], b64(token[3]), "cmake-include" if name == "include" else "cmake-source-reference", active,
                                      {"command": name, "list_role": "HEADER" if name == "set" and args and args[0][3] == b"HEADER" else "SOURCE"}])
        observed_refs = [[rr["evidence"]["byte_start"], rr["evidence"]["byte_end"], rr["value_bytes_base64"], rr["kind"], rr["condition_ids"], rr["attributes"]] for rr in ref_rows[r["id"]]]
        require(Counter(canonical(t) for t in expected_refs) == Counter(canonical(t) for t in observed_refs), "MULTIPLICITY_MISMATCH", f"CMake references {r['id']}")
    require(ncommand == len(commands) and not stack, "MULTIPLICITY_MISMATCH", f"CMake commands {path}")


def check_directives(path, blob, rows):
    actual = {r["evidence"]["byte_start"]: r for r in rows
              if r["kind"] in ("condition", "pp-directive", "macro-definition", "include")}
    expected = oracle_directives(blob)
    require(len(actual) == len(expected), "MULTIPLICITY_MISMATCH", f"directives: {path}")
    stack = []
    for start, end, name, value in expected:
        require(start in actual, "MISSING_ENTITY", f"{path}:{start}")
        r = actual[start]
        conds = [s["active"] for s in stack]
        require(r["evidence"]["byte_end"] == end, "BAD_SPAN", f"{path}:{start}")
        if name in ("if", "ifdef", "ifndef"):
            require(r["kind"] == "condition" and r["name"] == name and unb64(r["value_bytes_base64"]) == value and r["condition_ids"] == conds and not r["branch_prior_ids"], "CONDITION_MISMATCH", r["id"])
            stack.append({"active": r["id"], "branches": [r["id"]]})
        elif name in ("else", "elif"):
            require(bool(stack), "CONDITION_MISMATCH", "unmatched branch")
            level = stack[-1]
            require(r["kind"] == "condition" and r["name"] == name and unb64(r["value_bytes_base64"]) == value and r["condition_ids"] == conds[:-1] and r["branch_prior_ids"] == level["branches"], "CONDITION_MISMATCH", r["id"])
            level["branches"].append(r["id"])
            level["active"] = r["id"]
        else:
            require(r["condition_ids"] == conds, "CONDITION_MISMATCH", r["id"])
            if name == "define":
                m = re.fullmatch(rb"([A-Za-z_]\w*)(.*)", value, re.S)
                require(m is not None and r["kind"] == "macro-definition" and r["name"] == m[1].decode() and unb64(r["value_bytes_base64"]) == m[2].strip(), "DECLARATION_MISMATCH", r["id"])
            elif name == "include":
                m = re.fullmatch(rb'"([^"\n]+)"', value)
                require(r["kind"] == "include" and unb64(r["value_bytes_base64"]) == (m[1] if m else value), "DECLARATION_MISMATCH", r["id"])
            else:
                require(r["kind"] == "pp-directive" and r["name"] == name and unb64(r["value_bytes_base64"]) == value, "DECLARATION_MISMATCH", r["id"])
            if name == "endif":
                require(bool(stack), "CONDITION_MISMATCH", "unmatched endif")
                stack.pop()
    require(not stack, "CONDITION_MISMATCH", f"unclosed: {path}")


def check_cpp_lines(path, blob, rows, rc):
    """Independently compare the limited RC/config line-syntax projections."""
    visible = oracle_visible(blob)
    directives = {r["evidence"]["byte_start"]: r for r in rows if r["kind"] in ("condition", "pp-directive", "macro-definition", "include")}
    expected, active = [], []
    pos = 0
    lines = visible.splitlines(keepends=True)
    i = 0
    while i < len(lines):
        start = pos
        segment = lines[i]
        pos += len(lines[i])
        i += 1
        while lines[i-1].rstrip(b"\r\n").endswith(b"\\") and i < len(lines):
            segment += lines[i]
            pos += len(lines[i])
            i += 1
        if start in directives:
            r = directives[start]
            if r["kind"] == "condition":
                if r["name"] in ("else", "elif"):
                    active[-1] = r["id"]
                else:
                    active.append(r["id"])
            elif r["kind"] == "pp-directive" and r["name"] == "endif":
                active.pop()
            continue
        normalized = segment.replace(b"\\\r\n", b" ").replace(b"\\\n", b" ")
        if rc:
            m = re.fullmatch(rb'\s*([A-Za-z_]\w*|\d+)\s+(ICON|BITMAP|IMAGE)\s+(?:DISCARDABLE\s+)?"([^"\r\n]+)"\s*', normalized)
            if m:
                expected.append(["rc-asset", start, pos, None, b64(m[3]), active[:], {"symbol": m[1].decode(), "resource_kind": m[2].decode()}])
            elif normalized.strip():
                expected.append(["rc-opaque", start, pos, None, b64(blob[start:pos]), active[:], {}])
        else:
            if unb64(path) == b"src/config.h":
                m = re.fullmatch(rb"\s*([A-Za-z_]\w*)\s+([A-Za-z_]\w*)\s*((?:\[[^;]+\])*)\s*;\s*", normalized)
                if m:
                    expected.append(["config-field-syntax", start, pos, m[2].decode(), b64(m[3]), active[:], {"cpp_type": m[1].decode()}])
            quoted = re.compile(rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'')
            searchable = quoted.sub(lambda m: b" " * len(m[0]), normalized)
            for m in re.finditer(rb"\bconfig\s*\.\s*([A-Za-z_]\w*)", searchable):
                expected.append(["config-access", start+m.start(), start+m.end(), m[1].decode(), b64(blob[start:pos]), active[:], {"interpretation": "syntax-only; default/load/save/range/migration unresolved"}])
    kinds = {"rc-asset", "rc-opaque"} if rc else {"config-field-syntax", "config-access"}
    actual = [[r["kind"], r["evidence"]["byte_start"], r["evidence"]["byte_end"], r["name"], r["value_bytes_base64"], r["condition_ids"], r["attributes"]] for r in rows if r["kind"] in kinds]
    require(Counter(canonical(t) for t in actual) == Counter(canonical(t) for t in expected), "MULTIPLICITY_MISMATCH", f"RC/config syntax {path}")


def check_resolution(rec, entries):
    """Independent path walk and resolution classification, including links."""
    if rec["resolution"] == "not_applicable":
        require(rec["target_path_bytes_base64"] is None, "REFERENCE_MISMATCH", rec["id"])
        return
    literal = unb64(rec["value_bytes_base64"])
    if rec["kind"].startswith("xml-reference-") or rec["kind"] == "rc-asset":
        literal = literal.replace(b"\\", b"/")
    macro_include = False
    if rec["kind"] == "include":
        directives = oracle_directives(unb64(rec["evidence"]["raw_bytes_base64"]))
        macro_include = not directives or re.fullmatch(rb'"[^"\n]+"', directives[0][3]) is None
    if not literal or any(x in literal for x in (b"$", b"%", b"*", b"?", b";")) or literal[:1] in (b"/", b"\\") or re.match(rb"[A-Za-z]:", literal) or macro_include:
        target, resolution = None, "external_unresolved"
    else:
        parts = unb64(rec["evidence"]["path_bytes_base64"]).split(b"/")[:-1]
        resolution = None
        target = None
        for item in literal.split(b"/"):
            if item in (b"", b"."):
                continue
            if item == b"..":
                if not parts:
                    resolution = "root_escape"
                    break
                parts.pop()
            else:
                parts.append(item)
            possible = b64(b"/".join(parts))
            mode = entries.get(possible, {}).get("mode")
            if mode in ("120000", "160000"):
                target = possible
                resolution = "symlink_unexpanded" if mode == "120000" else "gitlink_unexpanded"
                break
        if resolution is None:
            target = b64(b"/".join(parts))
            resolution = "resolved_static" if target in entries else "missing_local"
    require((target, resolution) == (rec["target_path_bytes_base64"], rec["resolution"]), "REFERENCE_MISMATCH", rec["id"])


def validate(root, bundle, schema=True):
    if schema:
        validate_schema(bundle)
    entries, blobs = check_tree(root, bundle["manifest"])
    records = bundle["records"]
    index = {r["id"]: r for r in records}
    require(len(index) == len(records), "DUPLICATE_ID", "syntax occurrence")
    require(records == sorted(records, key=lambda r: (unb64(r["evidence"]["path_bytes_base64"]), r["evidence"]["byte_start"], r["kind"])), "ORDER_MISMATCH", "syntax occurrences")
    grouped = defaultdict(list)
    for r in records:
        e = r["evidence"]
        path = e["path_bytes_base64"]
        require(path in entries, "INVENTED_ENTITY", path)
        entry = entries[path]
        require(entry["kind"] == "blob" and entry["mode"] != "120000", "BAD_EVIDENCE", path)
        blob = blobs[entry["blob_oid"]]
        start, end = e["byte_start"], e["byte_end"]
        require(0 <= start < end <= len(blob), "BAD_SPAN", r["id"])
        require(e["blob_oid"] == entry["blob_oid"] and e["sha256"] == sha(blob) and unb64(e["raw_bytes_base64"]) == blob[start:end], "BAD_EVIDENCE", r["id"])
        require((e["line_start"], e["line_end"]) == (blob.count(b"\n", 0, start) + 1, blob.count(b"\n", 0, end - 1) + 1), "BAD_SPAN", r["id"])
        require(r["key"] == [path, start, r["kind"], start] and e["occurrence"] == start and r["id"] == identity(r["kind"], r["key"]), "BAD_ID", r["id"])
        require(r["semantic_owner"] == "unknown" and r["approval_ref"] is None, "UNAPPROVED_POLICY", r["id"])
        for ref in r["condition_ids"] + r["parent_ids"] + r["branch_prior_ids"]:
            require(ref in index and index[ref]["evidence"]["path_bytes_base64"] == path and index[ref]["evidence"]["byte_start"] <= start, "DANGLING_REFERENCE", ref)
        check_resolution(r, entries)
        grouped[path].append(r)
    checks = {"manifest_entries": len(entries), "evidence_occurrences": len(records), "xml_files": 0, "cpp_files": 0, "cmake_files": 0, "gradle_files": 0}
    for path, entry in entries.items():
        if entry["parser"] == "xml":
            check_xml(path, blobs[entry["blob_oid"]], grouped[path], index)
            checks["xml_files"] += 1
        elif entry["parser"] in ("cpp", "cpp-header", "rc"):
            check_directives(path, blobs[entry["blob_oid"]], grouped[path])
            if entry["parser"] == "rc" or unb64(path) in (b"src/config.h", b"src/config.cpp"):
                check_cpp_lines(path, blobs[entry["blob_oid"]], grouped[path], entry["parser"] == "rc")
            if unb64(path) == b"src/config.cpp":
                from .ini_facts import validate_ini
                validate_ini(path, blobs[entry["blob_oid"]], grouped[path])
            checks["cpp_files"] += 1
        elif entry["parser"] == "cmake":
            check_cmake(path, blobs[entry["blob_oid"]], grouped[path])
            checks["cmake_files"] += 1
        elif entry["parser"] == "gradle":
            check_gradle(path, blobs[entry["blob_oid"]], grouped[path])
            checks["gradle_files"] += 1
    observed = Counter((d["code"], tuple(d["subjects"])) for d in bundle["diagnostics"])
    expected = Counter((r["resolution"].upper(), (r["id"],)) for r in records if r["resolution"] not in ("not_applicable", "resolved_static"))
    for path, entry in entries.items():
        if entry["parser"] == "opaque" and "build-candidate" in entry["categories"]:
            expected[("UNSUPPORTED_ADDITION", (path,))] += 1
    folded = defaultdict(list)
    for path in entries:
        folded[unb64(path).lower()].append(path)
    for paths in folded.values():
        if len(paths) > 1:
            expected[("CASE_COLLISION", tuple(paths))] += 1
    definitions = defaultdict(list)
    for r in records:
        if r["kind"] == "macro-definition":
            definitions[(r["evidence"]["path_bytes_base64"], r["name"])].append(r)
    for rows in definitions.values():
        if len(rows) > 1:
            code = "DEFINITION_CONFLICT" if len({r["value_bytes_base64"] for r in rows}) > 1 else "DUPLICATE_DEFINITION"
            expected[(code, tuple(r["id"] for r in rows))] += 1
    require(not expected - observed, "DIAGNOSTIC_MISSING", str(list((expected - observed).keys())[:3]))
    expected_coverage = [{"path_bytes_base64": path, "parser": entry["parser"], "record_count": len(grouped[path])}
                         for path, entry in sorted(entries.items(), key=lambda item: unb64(item[0])) if entry["parser"] != "opaque"]
    require(bundle["coverage"] == expected_coverage, "COVERAGE_MISMATCH", "parsed input occurrence counts")
    checks["scope"] = "independent tree/blob/evidence/XML/directive/CMake/Gradle/reference checks; config field semantics and effective profiles not certified"
    return checks
