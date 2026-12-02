"""Literal machine bindings and extracted config facts, before product policy."""

import re
from collections import Counter, defaultdict
from pathlib import Path
from xml.etree import ElementTree

from .canonical import Refusal, b64, canonical, identity, sha, unb64
from .ini_facts import active_conditions
from .resources import expression_truth, token_evidence
from .source import Snapshot
from .syntax import mask_comments
from .validate import oracle_directives, require


def validate_target_schema(kind, data):
    from jsonschema import Draft202012Validator
    from .canonical import strict_load
    schema = strict_load((Path(__file__).parent / "schemas" / (kind+".schema.json")).read_bytes())
    Draft202012Validator.check_schema(schema)
    error = next(Draft202012Validator(schema).iter_errors(data), None)
    if error:
        raise Refusal("TARGET_SCHEMA_MISMATCH", f"{kind}: {list(error.path)}: {error.message}", 10)


def target_identity(platform, frontend, machine):
    if frontend not in ("gui", "headless") or any(not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]*", value) for value in (platform, machine)):
        raise Refusal("INVALID_TARGET_IDENTITY", "platform/frontend/machine", 10)
    return {"platform": platform, "frontend": frontend, "machine": machine}


def machine_binding(bundle, target):
    index = {r["id"]: r for r in bundle["records"]}
    groups = defaultdict(list)
    for r in bundle["records"]:
        groups[unb64(r["evidence"]["path_bytes_base64"])].append(r)
    dispatch = defaultdict(list)
    for r in groups[b"src/vm/vm.h"]:
        if r["kind"] == "include":
            selectors = [index[c] for c in r["condition_ids"] if index[c]["name"] == "ifdef"]
            if selectors:
                name = unb64(selectors[-1]["value_bytes_base64"]).decode("ascii")
                if re.fullmatch(r"[A-Za-z_]\w*", name):
                    dispatch[name].append(r)
    project_paths = [p for p in groups if p.startswith(b"vc++2017/") and Path(p.decode("utf-8")).stem == target["machine"] and p.endswith(b".vcxproj")]
    declarations = defaultdict(list)
    anchors = []
    for path in sorted(project_paths):
        for r in groups[path]:
            if r["kind"] == "xml-text" and r["name"] == "PreprocessorDefinitions":
                anchors.append(r["id"])
                for token in unb64(r["value_bytes_base64"]).decode("utf-8").split(";"):
                    name = token.strip().split("=", 1)[0]
                    if name in dispatch:
                        declarations[name].append(r["id"])
    flavors = [r for r in groups[b"androidstudio/app/build.gradle"] if r["kind"] == "gradle-block" and r["name"] == target["machine"] and r["parent_ids"] and index[r["parent_ids"][-1]]["name"] == "productFlavors"]
    for flavor in flavors:
        anchors.append(flavor["id"])
        tokens = [r for r in groups[b"androidstudio/app/build.gradle"] if r["kind"] == "gradle-token" and flavor["id"] in r["parent_ids"]]
        flavor_macros = {m.decode() for r in tokens for m in re.findall(rb"-D([A-Za-z_]\w*)=1", unb64(r["value_bytes_base64"]))}
        for command in groups[b"androidstudio/app/src/main/cpp/CMakeLists.txt"]:
            if command["kind"] != "cmake-command" or command["name"] not in ("if", "elseif") or unb64(command["value_bytes_base64"]).strip().decode() not in flavor_macros:
                continue
            anchors.append(command["id"])
            for r in groups[b"androidstudio/app/src/main/cpp/CMakeLists.txt"]:
                if r["kind"] == "cmake-argument" and command["id"] in r["condition_ids"]:
                    for name in re.findall(rb"-D([A-Za-z_]\w*)", unb64(r["value_bytes_base64"])):
                        name = name.decode()
                        if name in dispatch:
                            declarations[name].append(r["id"])
    if not declarations:
        raise Refusal("MACHINE_BINDING_UNRESOLVED", "no literal build definition to VM dispatch edge: " + target["machine"], 20)
    bindings, header_definitions = [], []
    for name in sorted(declarations):
        for d in dispatch[name]:
            bindings.append({"selector": name, "declaration_ids": declarations[name], "dispatch_id": d["id"],
                             "header_path_bytes_base64": d["target_path_bytes_base64"], "resolution": d["resolution"]})
            if d["resolution"] == "resolved_static":
                path = unb64(d["target_path_bytes_base64"])
                header_definitions.extend({"symbol": r["name"], "record_id": r["id"], "expression_bytes_base64": r["value_bytes_base64"], "condition_ids": r["condition_ids"]}
                                          for r in groups[path] if r["kind"] == "macro-definition" and r["name"] in ("DEVICE_NAME", "CONFIG_NAME"))
    return {"schema_version": "0.1.0-machine-binding", "identity": target,
            "identity_digest": sha(canonical([target[k] for k in ("platform", "frontend", "machine")])),
            "source_manifest_digest": bundle["manifest"]["declared_input_digest"], "literal_build_anchors": anchors,
            "bindings": bindings, "name_definitions": header_definitions,
            "resolution_status": "dispatch-observed-profile-unresolved", "effective_platform_flags_adopted": []}


def validate_binding(root, bundle, binding):
    """VM scanner + separate XML parser check the literal selector/header edge."""
    target = binding["identity"]
    require(target_identity(**target) == target and binding["identity_digest"] == sha(canonical([target[k] for k in ("platform", "frontend", "machine")])), "FRONTEND_IDENTITY_MISMATCH", "binding identity")
    snapshot = Snapshot(root, bundle["manifest"]["source_commit"])
    vm = snapshot.read(b"src/vm/vm.h")
    active = []
    expected_dispatch = set()
    for start, end, name, value in oracle_directives(vm):
        if name in ("ifdef", "ifndef", "if"):
            active.append((name, value))
        elif name in ("else", "elif"):
            active[-1] = (name, value)
        elif name == "endif":
            active.pop()
        elif name == "include":
            m = re.fullmatch(rb'"([^"\n]+)"', value)
            selectors = [v for kind, v in active if kind == "ifdef"]
            if m and selectors:
                expected_dispatch.add((selectors[-1].decode(), b64(b"src/vm/"+m[1])))
    literal_definitions = set()
    for path, entry in snapshot.entries.items():
        if path.startswith(b"vc++2017/") and path.endswith(b".vcxproj") and Path(path.decode()).stem == target["machine"]:
            doc = ElementTree.fromstring(snapshot.read(path))
            for element in doc.iter():
                if element.tag.rsplit("}", 1)[-1] == "PreprocessorDefinitions":
                    literal_definitions.update(t.strip().split("=", 1)[0] for t in (element.text or "").split(";"))
    index = {r["id"]: r for r in bundle["records"]}
    keys = set()
    for b in binding["bindings"]:
        pair = (b["selector"], b["header_path_bytes_base64"])
        require(pair in expected_dispatch and pair not in keys, "MACHINE_BINDING_MISMATCH", str(pair))
        keys.add(pair)
        require(b["selector"] in literal_definitions, "MACHINE_BINDING_MISMATCH", "Windows literal definition missing")
        require(b["declaration_ids"] and all(r in index and b["selector"].encode() in unb64(index[r]["value_bytes_base64"]) for r in b["declaration_ids"]), "BAD_EVIDENCE", "VM definition references")
        require(b["dispatch_id"] in index and index[b["dispatch_id"]]["target_path_bytes_base64"] == b["header_path_bytes_base64"], "BAD_EVIDENCE", "dispatch reference")
    for item in binding["name_definitions"]:
        r = index.get(item["record_id"])
        require(r is not None and r["kind"] == "macro-definition" and item["symbol"] == r["name"] and item["expression_bytes_base64"] == r["value_bytes_base64"] and item["condition_ids"] == r["condition_ids"], "BAD_EVIDENCE", "name definition")
    require(keys == {p for p in expected_dispatch if p[0] in literal_definitions}, "MACHINE_BINDING_MISMATCH", "complete literal selector/header set")
    expected_names = []
    for path in sorted({unb64(p[1]) for p in keys if p[1] is not None}):
        if path not in snapshot.entries:
            continue
        for start, end, command, value in oracle_directives(snapshot.read(path)):
            if command == "define":
                m = re.fullmatch(rb"(DEVICE_NAME|CONFIG_NAME)\s+(.+)", value, re.S)
                if m:
                    expected_names.append([b64(path), start, m[1].decode(), b64(m[2].strip())])
    observed_names = [[index[d["record_id"]]["evidence"]["path_bytes_base64"], index[d["record_id"]]["evidence"]["byte_start"], d["symbol"], d["expression_bytes_base64"]] for d in binding["name_definitions"]]
    require(Counter(map(canonical, observed_names)) == Counter(map(canonical, expected_names)), "MACHINE_NAME_MULTIPLICITY_MISMATCH", "all conditional name definitions")
    require(binding["source_manifest_digest"] == bundle["manifest"]["declared_input_digest"], "STALE_INPUT", "binding digest")
    return {"literal_selector_header_edges": len(keys), "names_preserved_conditionally": len(binding["name_definitions"]), "effective_profile_claim": False}


def structural_guards(bundle, path):
    rows = [r for r in bundle["records"] if unb64(r["evidence"]["path_bytes_base64"]) == path and r["kind"] in ("condition", "macro-definition", "pp-directive", "include")]
    if len(rows) >= 3 and rows[0]["kind"] == "condition" and rows[0]["name"] == "ifndef" and rows[1]["kind"] == "macro-definition" and unb64(rows[0]["value_bytes_base64"]).strip().decode() == rows[1]["name"] and rows[-1]["kind"] == "pp-directive" and rows[-1]["name"] == "endif":
        return {rows[0]["id"]}
    return set()


def config_profile(bundle, binding, resource_profile):
    """Positive source facts only. Missing macros are never set to false."""
    states = {k: dict(v) for k, v in resource_profile["macro_states"].items()}
    proof = {k: {"basis": "explicit fixture-only profile" if resource_profile["scope"] == "fixture-only" else "explicit Q4 resource/wasm profile", "record_ids": []} for k in states}
    for edge in binding["bindings"]:
        states[edge["selector"]] = {"defined": True, "value": None}
        proof[edge["selector"]] = {"basis": "fixture-only literal build/dispatch evidence" if resource_profile["scope"] == "fixture-only" else "Q4 literal machine selection plus build declaration and vm.h dispatch", "record_ids": edge["declaration_ids"]+[edge["dispatch_id"]]}
    conditions = {r["id"]: r for r in bundle["records"] if r["kind"] == "condition"}
    for path64 in sorted({b["header_path_bytes_base64"] for b in binding["bindings"] if b["resolution"] == "resolved_static"}):
        path = unb64(path64)
        guards = structural_guards(bundle, path)
        active_cache = {}
        definitions = [r for r in bundle["records"] if r["kind"] == "macro-definition" and r["evidence"]["path_bytes_base64"] == path64]
        def active(cid):
            if cid in guards:
                return True
            if cid in active_cache:
                return active_cache[cid]
            r = conditions[cid]
            expr = unb64(r["value_bytes_base64"]).decode().strip()
            if r["name"] in ("ifdef", "ifndef"):
                v = states.get(expr, {}).get("defined")
                own = None if v is None else not v if r["name"] == "ifndef" else v
            else:
                own = True if r["name"] == "else" else expression_truth(expr, states)
            inputs = [own]+[active(c) for c in r["condition_ids"]]+[None if active(c) is None else not active(c) for c in r["branch_prior_ids"]]
            active_cache[cid] = False if False in inputs else None if None in inputs else True
            return active_cache[cid]
        for r in definitions:
            if all(active(c) is True for c in r["condition_ids"]):
                states[r["name"]] = {"defined": True, "value": unb64(r["value_bytes_base64"]).decode("ascii")}
                proof[r["name"]] = {"basis": "positive definition in selected VM header; source condition proven true", "record_ids": [r["id"]]}
        byname = defaultdict(list)
        for r in definitions:
            byname[r["name"]].append(r)
        for name, rows in byname.items():
            if name in states:
                continue
            paths = [[c for c in r["condition_ids"] if c not in guards] for r in rows]
            if paths and all(len(path) == 1 for path in paths):
                branches = {path[0] for path in paths}
                final_else = next((conditions[c] for c in branches if conditions[c]["name"] == "else"), None)
                if final_else and branches == {final_else["id"], *final_else["branch_prior_ids"]}:
                    states[name] = {"defined": True, "value": None}
                    proof[name] = {"basis": "definition exists in every arm of an exhaustive source branch; value remains unresolved", "record_ids": [r["id"] for r in rows]}
    return {"schema_version": "0.1.0-config-profile", "scope": resource_profile["scope"], **binding["identity"], "macro_states": states,
            "macro_evidence": proof, "source_manifest_digest": bundle["manifest"]["declared_input_digest"],
            "unknown_as_false": False, "migration_policy_adopted": False}


def config_inventory(root, bundle, target, profile):
    snapshot = Snapshot(root, bundle["manifest"]["source_commit"])
    rows = [r for r in bundle["records"] if unb64(r["evidence"]["path_bytes_base64"]) in (b"src/config.h", b"src/config.cpp")]
    declarations, assignments, unsupported = [], [], []
    header = snapshot.read(b"src/config.h")
    clean = mask_comments(header)
    begin = re.search(rb"typedef\s+struct\s*\{", clean)
    end = re.search(rb"\}\s*config_t\s*;", clean)
    if begin is None or end is None or begin.end() >= end.start():
        raise Refusal("CONFIG_STRUCT_UNSUPPORTED", "one config_t struct required", 20)
    body = bytearray(clean[begin.end():end.start()])
    for m in re.finditer(rb"^[ \t]*#.*(?:\r?\n|$)", body, re.M):
        body[m.start():m.end()] = bytes(10 if n == 10 else 13 if n == 13 else 32 for n in body[m.start():m.end()])
    for statement in re.finditer(rb"([^;]+);", body):
        raw = statement[1].strip()
        at = begin.end()+statement.start(1)+len(statement[1])-len(statement[1].lstrip())
        match = re.fullmatch(rb"([A-Za-z_]\w*)\s+(.+)", raw, re.S)
        if not match:
            unsupported.append({"code": "CONFIG_DECLARATION_UNSUPPORTED", "evidence": token_evidence(snapshot, b"src/config.h", at, begin.end()+statement.end())})
            continue
        cpp_type = match[1].decode()
        for declarator in match[2].split(b","):
            dm = re.fullmatch(rb"\s*([A-Za-z_]\w*)\s*((?:\[[^\]]*\]\s*)*)", declarator, re.S)
            if not dm:
                unsupported.append({"code": "CONFIG_DECLARATOR_UNSUPPORTED", "evidence": token_evidence(snapshot, b"src/config.h", at, begin.end()+statement.end())})
                continue
            name = dm[1].decode()
            eid = token_evidence(snapshot, b"src/config.h", at, begin.end()+statement.end())
            declarations.append({"id": identity("config-field", [eid["path_bytes_base64"], at, name]), "name": name,
                                 "cpp_type": cpp_type, "array_expressions_bytes_base64": b64(dm[2].strip()),
                                 "condition_ids": active_conditions(rows, b"src/config.h", at), "evidence": eid,
                                 "owner": "unknown", "range": None, "migration_rule": None})
    source = snapshot.read(b"src/config.cpp")
    cpp = mask_comments(source)
    for function in re.finditer(rb"\b(?:void|bool|BOOL|int)\s+([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{", cpp):
        if function[1] != b"initialize_config":
            unsupported.append({"code": "CONFIG_FUNCTION_PROJECTION_REQUIRED", "evidence": token_evidence(snapshot, b"src/config.cpp", function.start(), function.end())})
    init = re.search(rb"\bvoid\s+initialize_config\s*\(\s*\)\s*\{", cpp)
    init_end = None
    baseline = []
    if init:
        depth = 1
        token_pattern = rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]'
        for tok in re.finditer(token_pattern, cpp[init.end():]):
            if tok[0] == b"{":
                depth += 1
            elif tok[0] == b"}":
                depth -= 1
                if depth == 0:
                    init_end = init.end()+tok.start()
                    break
        if init_end is None:
            raise Refusal("CONFIG_INITIALIZER_UNSUPPORTED", "unclosed initialize_config", 20)
        init_bytes = cpp[init.end():init_end]
        searchable = re.sub(rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', lambda m: b" "*len(m[0]), init_bytes)
        for m in re.finditer(rb"\bconfig\s*\.\s*([A-Za-z_]\w*)(\s*(?:\[[^\]]+\]\s*)*)\s*=(?!=)([^;]+);", searchable, re.S):
            start, finish = init.end()+m.start(), init.end()+m.end()
            assignments.append({"id": identity("config-default", [start, m[1].decode()]), "field": m[1].decode(),
                                "subscript_bytes_base64": b64(init_bytes[m.start(2):m.end(2)].strip()), "expression_bytes_base64": b64(init_bytes[m.start(3):m.end(3)].strip()),
                                "condition_ids": active_conditions(rows, b"src/config.cpp", start),
                                "evidence": token_evidence(snapshot, b"src/config.cpp", start, finish)})
        for m in re.finditer(rb"\bmemset\s*\(\s*&config\s*,\s*0\s*,\s*sizeof\s*\(\s*config_t\s*\)\s*\)\s*;", cpp[init.end():init_end]):
            baseline.append(token_evidence(snapshot, b"src/config.cpp", init.end()+m.start(), init.end()+m.end()))
        loops = list(re.finditer(rb"\b(?:for|while|if|switch)\s*\(", cpp[init.end():init_end]))
        for m in loops:
            at = init.end()+m.start()
            unsupported.append({"code": "CONFIG_STRUCTURED_INITIALIZER_REQUIRES_IR", "evidence": token_evidence(snapshot, b"src/config.cpp", at, init.end()+m.end())})
    else:
        unsupported.append({"code": "CONFIG_INITIALIZER_MISSING", "evidence": token_evidence(snapshot, b"src/config.cpp", 0, max(1, min(len(source), 64)))})
    calls = []
    for r in rows:
        if r["kind"] == "ini-profile-call":
            args = [a for a in rows if a["kind"] == "ini-argument" and a["parent_ids"] == [r["id"]]]
            calls.append({"record_id": r["id"], "function": r["name"], "condition_ids": r["condition_ids"],
                          "arguments": [{"role": a["name"], "expression_bytes_base64": a["value_bytes_base64"], "literal_status": a["attributes"]["literal_status"], "evidence": a["evidence"]} for a in args],
                          "evidence": r["evidence"]})
    guards = structural_guards(bundle, b"src/config.h") | structural_guards(bundle, b"src/config.cpp")
    macros = defaultdict(list)
    for r in rows:
        if r["kind"] == "condition" and r["id"] not in guards:
            for name in re.findall(rb"[A-Za-z_]\w*", unb64(r["value_bytes_base64"])):
                name = name.decode()
                if name != "defined":
                    macros[name].append(r["id"])
    inventory_macros = [{"name": name, "state": "defined" if profile["macro_states"][name]["defined"] else "undefined",
                         "value": profile["macro_states"][name]["value"], "condition_ids": refs,
                         "basis": "explicit target profile"} if name in profile["macro_states"] else
                        {"name": name, "state": "unknown", "value": None, "condition_ids": refs, "basis": "no established wasm config compile/migration policy"}
                        for name, refs in sorted(macros.items())]
    return {"schema_version": "0.1.0-config-inventory", "identity": target,
            "source_manifest_digest": bundle["manifest"]["declared_input_digest"], "declarations": declarations,
            "initialization_baseline": baseline, "default_assignments": assignments, "ini_calls": calls,
            "structural_guard_ids": sorted(guards), "macro_inventory": inventory_macros,
            "unsupported_constructs": unsupported, "policy_adoption_performed": False}


def validate_config_inventory(root, bundle, inventory, profile):
    """Separate declaration tokenizer, plus exact source/INI/default evidence."""
    from .validate import oracle_visible
    snapshot = Snapshot(root, bundle["manifest"]["source_commit"])
    blob = snapshot.read(b"src/config.h")
    visible = oracle_visible(blob)
    start = re.search(rb"typedef\s+struct\s*\{", visible)
    end = re.search(rb"\}\s*config_t\s*;", visible)
    require(start is not None and end is not None, "CONFIG_STRUCT_UNSUPPORTED", "config_t")
    body = re.sub(rb"^[ \t]*#.*$", lambda m: b" "*len(m[0]), visible[start.end():end.start()], flags=re.M)
    expected = []
    # Tokenize declarations independently; only tokens outside array brackets
    # can name fields. Commas retain each declarator, rather than a set.
    for statement in body.split(b";")[:-1]:
        words = list(re.finditer(rb"[A-Za-z_]\w*|[^\s]", statement))
        require(bool(words), "CONFIG_DECLARATION_UNSUPPORTED", "empty declaration")
        typ = words[0][0].decode()
        depth, want_name = 0, True
        for token in words[1:]:
            if token[0] == b"[":
                depth += 1
            elif token[0] == b"]":
                depth -= 1
            elif depth == 0 and token[0] == b",":
                want_name = True
            elif depth == 0 and want_name:
                require(re.fullmatch(rb"[A-Za-z_]\w*", token[0]) is not None, "CONFIG_DECLARATION_UNSUPPORTED", "declarator")
                expected.append([token[0].decode(), typ])
                want_name = False
    require(Counter(canonical(t) for t in expected) == Counter(canonical([d["name"], d["cpp_type"]]) for d in inventory["declarations"]), "CONFIG_DECLARATION_MISMATCH", "all field/type tuples")
    ids = [d["id"] for d in inventory["declarations"]]
    require(len(ids) == len(set(ids)), "DUPLICATE_ID", "config declaration")
    def evidence(e):
        path = unb64(e["path_bytes_base64"])
        data = snapshot.read(path)
        require(e["blob_oid"] == snapshot.entries[path]["blob_oid"] and e["sha256"] == snapshot.entries[path]["sha256"] and unb64(e["raw_bytes_base64"]) == data[e["byte_start"]:e["byte_end"]] and e["line_start"] == data.count(b"\n", 0, e["byte_start"])+1, "BAD_EVIDENCE", "config source span")
    config_rows = [r for r in bundle["records"] if unb64(r["evidence"]["path_bytes_base64"]) in (b"src/config.cpp", b"src/config.h")]
    for d in inventory["declarations"]:
        evidence(d["evidence"])
        raw = oracle_visible(unb64(d["evidence"]["raw_bytes_base64"]))
        require(re.search(rb"\b"+d["name"].encode()+rb"\b", raw) is not None and d["owner"] == "unknown" and d["range"] is None and d["migration_rule"] is None, "UNAPPROVED_CONFIG_POLICY", d["name"])
        dimensions = re.search(rb"\b"+d["name"].encode()+rb"\s*((?:\[[^\]]*\]\s*)*)", raw)
        require(dimensions is not None and b64(dimensions[1].strip()) == d["array_expressions_bytes_base64"] and d["condition_ids"] == active_conditions(config_rows, b"src/config.h", d["evidence"]["byte_start"]), "CONFIG_DECLARATION_MISMATCH", "array/condition: "+d["name"])
    for d in inventory["default_assignments"]:
        evidence(d["evidence"])
        raw = oracle_visible(unb64(d["evidence"]["raw_bytes_base64"]))
        require(re.search(rb"\bconfig\s*\.\s*"+d["field"].encode()+rb"\b", raw) is not None and unb64(d["expression_bytes_base64"]) in raw, "CONFIG_DEFAULT_MISMATCH", d["field"])
        require(d["condition_ids"] == active_conditions(config_rows, b"src/config.cpp", d["evidence"]["byte_start"]), "CONDITION_MISMATCH", "default: "+d["field"])
    # Token-first initializer oracle: quoted trap text is a single token, and
    # a semicolon within a string cannot end an assignment occurrence.
    cpp = oracle_visible(snapshot.read(b"src/config.cpp"))
    tokens = list(re.finditer(rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[A-Za-z_]\w*|[^\s]', cpp))
    expected_defaults = []
    begin_fn = re.search(rb"\bvoid\s+initialize_config\s*\(\s*\)\s*\{", cpp)
    if begin_fn:
        depth, inside = 1, []
        for token in tokens:
            if token.start() < begin_fn.end():
                continue
            if token[0] == b"{":
                depth += 1
            elif token[0] == b"}":
                depth -= 1
            if not depth:
                break
            inside.append(token)
        i = 0
        while i+3 < len(inside):
            if inside[i][0] == b"config" and inside[i+1][0] == b"." and re.fullmatch(rb"[A-Za-z_]\w*", inside[i+2][0]):
                j = i+3
                while j < len(inside) and inside[j][0] == b"[":
                    while j < len(inside) and inside[j][0] != b"]":
                        j += 1
                    j += 1
                if j+1 < len(inside) and inside[j][0] == b"=" and inside[j+1][0] != b"=":
                    k = j+1
                    while k < len(inside) and inside[k][0] != b";":
                        k += 1
                    require(k < len(inside), "CONFIG_DEFAULT_MISMATCH", "unclosed default statement")
                    expected_defaults.append([inside[i+2][0].decode(), b64(cpp[inside[j].end():inside[k].start()].strip()), inside[i].start(), inside[k].end()])
                    i = k
            i += 1
    actual_defaults = [[d["field"], d["expression_bytes_base64"], d["evidence"]["byte_start"], d["evidence"]["byte_end"]] for d in inventory["default_assignments"]]
    require(Counter(map(canonical, actual_defaults)) == Counter(map(canonical, expected_defaults)), "CONFIG_DEFAULT_MULTIPLICITY_MISMATCH", "all initialization assignment occurrences")
    records = {r["id"]: r for r in bundle["records"]}
    expected_calls = {r["id"] for r in bundle["records"] if r["kind"] == "ini-profile-call"}
    actual_calls = [r["record_id"] for r in inventory["ini_calls"]]
    require(len(actual_calls) == len(expected_calls) and set(actual_calls) == expected_calls, "CONFIG_INI_MULTIPLICITY_MISMATCH", "INI calls/declarations")
    for call in inventory["ini_calls"]:
        original = records[call["record_id"]]
        require(call["evidence"] == original["evidence"] and call["condition_ids"] == original["condition_ids"], "BAD_EVIDENCE", "INI occurrence")
        expected_args = Counter(canonical([a["name"], a["value_bytes_base64"], a["evidence"]]) for a in bundle["records"] if a["kind"] == "ini-argument" and a["parent_ids"] == [call["record_id"]])
        actual_args = Counter(canonical([a["role"], a["expression_bytes_base64"], a["evidence"]]) for a in call["arguments"])
        require(actual_args == expected_args, "CONFIG_INI_MULTIPLICITY_MISMATCH", "section/key/default/value arguments")
    guard_ids = structural_guards(bundle, b"src/config.h") | structural_guards(bundle, b"src/config.cpp")
    require(set(inventory["structural_guard_ids"]) == guard_ids, "CONDITION_MISMATCH", "config include guards")
    expected_macros = defaultdict(list)
    for r in bundle["records"]:
        if r["kind"] == "condition" and r["id"] not in guard_ids and unb64(r["evidence"]["path_bytes_base64"]) in (b"src/config.h", b"src/config.cpp"):
            for name in re.findall(rb"[A-Za-z_]\w*", unb64(r["value_bytes_base64"])):
                if name != b"defined":
                    expected_macros[name.decode()].append(r["id"])
    macro_rows = {r["name"]: r for r in inventory["macro_inventory"]}
    require(len(macro_rows) == len(inventory["macro_inventory"]) and macro_rows.keys() == expected_macros.keys(), "CONFIG_MACRO_MISMATCH", "macro inventory completeness")
    for name, refs in expected_macros.items():
        r = macro_rows[name]
        explicit = profile["macro_states"].get(name)
        state = ("defined" if explicit["defined"] else "undefined") if explicit is not None else "unknown"
        require(r["state"] == state and r["value"] == (explicit["value"] if explicit else None) and r["condition_ids"] == refs, "CONFIG_MACRO_MISMATCH", name)
    require(inventory["source_manifest_digest"] == bundle["manifest"]["declared_input_digest"], "STALE_INPUT", "config digest")
    return {"field_declarations": len(expected), "default_assignment_occurrences": len(inventory["default_assignments"]), "ini_call_or_declarations": len(actual_calls), "policy_adopted": False}


def config_generation_plan(bundle, inventory, profile):
    """Fail before projection when a consumed condition is not established."""
    if inventory["identity"] != {k: profile[k] for k in ("platform", "frontend", "machine")}:
        raise Refusal("FRONTEND_IDENTITY_MISMATCH", "config identity/profile", 10)
    conditions = {r["id"]: r for r in bundle["records"] if r["kind"] == "condition"}
    guards = set(inventory["structural_guard_ids"])
    cache = {}
    def active(cid):
        if cid in guards:
            return True  # verified outer include guard, replaced by #pragma once
        if cid in cache:
            return cache[cid]
        r = conditions[cid]
        expr = unb64(r["value_bytes_base64"]).decode().strip()
        if r["name"] in ("ifdef", "ifndef"):
            v = profile["macro_states"].get(expr, {}).get("defined")
            own = None if v is None else not v if r["name"] == "ifndef" else v
        else:
            own = True if r["name"] == "else" else expression_truth(expr, profile["macro_states"])
        values = [own]+[active(c) for c in r["condition_ids"]]+[None if active(c) is None else not active(c) for c in r["branch_prior_ids"]]
        cache[cid] = False if False in values else None if None in values else True
        return cache[cid]
    relevant = [r for r in bundle["records"] if r["kind"] == "condition" and unb64(r["evidence"]["path_bytes_base64"]) in (b"src/config.h", b"src/config.cpp") and r["id"] not in guards]
    trace = [{"condition_id": r["id"], "truth": active(r["id"]), "evidence": r["evidence"],
              "macro_names": sorted(set(n.decode() for n in re.findall(rb"[A-Za-z_]\w*", unb64(r["value_bytes_base64"])) if n != b"defined"))} for r in relevant]
    unresolved = [r for r in trace if r["truth"] is None]
    if unresolved:
        return {"code": "CONFIG_PROFILE_REQUIRED", "exit_code": 20, "identity": inventory["identity"],
                "unresolved_conditions": unresolved, "condition_trace": trace,
                "macro_inventory": inventory["macro_inventory"], "files": {}, "policy_adoption_performed": False}
    if inventory["unsupported_constructs"]:
        return {"code": "CONFIG_EXTRACTION_INCOMPLETE", "exit_code": 20, "identity": inventory["identity"],
                "unsupported_constructs": inventory["unsupported_constructs"], "condition_trace": trace, "files": {}}
    # Only an explicitly supported scalar initializer can be rendered. Never
    # copy a whole legacy config body and call it a newly extracted product.
    chosen = lambda ids: all(active(c) for c in ids)
    fields = [d for d in inventory["declarations"] if chosen(d["condition_ids"])]
    names = [d["name"] for d in fields]
    if len(names) != len(set(names)):
        raise Refusal("CONFIG_DUPLICATE_FIELD", "active config_t declarations", 10)
    header = "#pragma once\n#include <stdint.h>\ntypedef struct {\n"
    for d in fields:
        header += "  " + d["cpp_type"] + " " + d["name"] + unb64(d["array_expressions_bytes_base64"]).decode("ascii") + ";\n"
    header += "} config_t;\nextern config_t config;\nvoid initialize_config();\n"
    source = '#include "config.h"\n#include <string.h>\nconfig_t config;\nvoid initialize_config() {\n'
    if inventory["initialization_baseline"]:
        source += "  memset(&config, 0, sizeof(config_t));\n"
    for d in inventory["default_assignments"]:
        if chosen(d["condition_ids"]):
            source += "  config."+d["field"]+unb64(d["subscript_bytes_base64"]).decode("ascii")+" = "+unb64(d["expression_bytes_base64"]).decode("ascii")+";\n"
    source += "}\n"
    if inventory["ini_calls"]:
        return {"code": "CONFIG_LOAD_SAVE_PROJECTION_REQUIRED", "exit_code": 20, "identity": inventory["identity"],
                "unprojected_ini_calls": [r["record_id"] for r in inventory["ini_calls"]], "files": {}}
    return {"code": "CONFIG_SCALAR_PROJECTION_READY", "exit_code": 0, "identity": inventory["identity"],
            "files": {"src/config.h": header.encode("ascii"), "src/config.cpp": source.encode("ascii")},
            "condition_trace": trace, "policy_adoption_performed": False}
