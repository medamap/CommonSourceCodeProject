"""Full-coverage guarded translation IR for source-faithful config derivation.

Expressions are opaque source tokens. Functions, loops, blocks and statements
remain structured; only established preprocessing guards are projected away.
"""

import posixpath
import re
from collections import Counter

from .canonical import Refusal, b64, canonical, identity, sha, unb64
from .resources import expression_truth, token_evidence
from .source import resolve
from .syntax import mask_comments
from .validate import oracle_directives, oracle_visible, require


LEXER = re.compile(rb'(?P<space>\s+)|(?P<comment>/\*.*?\*/|//[^\r\n]*)|(?P<string>"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\')|(?P<identifier>[A-Za-z_]\w*)|(?P<number>[0-9]+(?:\.[0-9]+)?)|(?P<punct>[^\s])', re.S)


def build_ir(snapshot, path):
    data = snapshot.read(path)
    directives = {a: (b, name, value) for a, b, name, value in oracle_directives(data)}
    tokens, conditions, active, branches = [], [], [], []
    offset = 0
    while offset < len(data):
        if offset in directives:
            end, name, value = directives[offset]
            cid = identity("guarded-directive", [b64(path), offset])
            token = {"id": cid, "kind": "directive", "name": name, "value_bytes_base64": b64(value),
                     "condition_ids": active[:], "evidence": token_evidence(snapshot, path, offset, end)}
            if name in ("if", "ifdef", "ifndef"):
                conditions.append(cid)
                active.append(cid)
                branches.append([cid])
            elif name in ("elif", "else"):
                if not active:
                    raise Refusal("CONFIG_IR_SYNTAX", "unmatched branch")
                token["condition_ids"] = active[:-1]
                token["prior_ids"] = branches[-1][:]
                active[-1] = cid
                branches[-1].append(cid)
                conditions.append(cid)
            elif name == "endif":
                if not active:
                    raise Refusal("CONFIG_IR_SYNTAX", "unmatched endif")
                active.pop()
                branches.pop()
            tokens.append(token)
            offset = end
            continue
        next_directive = min((n for n in directives if n > offset), default=len(data))
        match = LEXER.match(data, offset, next_directive)
        if match is None or match.end() <= offset:
            raise Refusal("CONFIG_IR_SYNTAX", f"uncovered byte {offset}")
        tokens.append({"id": identity("guarded-token", [b64(path), offset]), "kind": match.lastgroup,
                       "name": None, "value_bytes_base64": b64(match[0]), "condition_ids": active[:],
                       "evidence": token_evidence(snapshot, path, offset, match.end())})
        offset = match.end()
    if active:
        raise Refusal("CONFIG_IR_SYNTAX", "unclosed guard")
    nodes = structure(tokens, path)
    return {"schema_version": "0.1.0-guarded-config-ir", "path_bytes_base64": b64(path),
            "source_sha256": sha(data), "source_byte_count": len(data), "tokens": tokens,
            "structural_nodes": nodes, "condition_ids": conditions}


def structure(tokens, path):
    significant = [(i, t, unb64(t["value_bytes_base64"])) for i, t in enumerate(tokens) if t["kind"] not in ("space", "comment", "directive")]
    nodes, stack, parentheses, statement_start = [], [], [], 0
    previous_closed = None
    for at, (idx, token, value) in enumerate(significant):
        if value == b"(":
            parentheses.append(at)
        elif value == b")":
            if not parentheses:
                raise Refusal("CONFIG_IR_STRUCTURE", "unmatched parenthesis")
            previous_closed = (parentheses.pop(), at)
        elif value == b"{":
            kind, name = "block", None
            if previous_closed and previous_closed[1] == at-1:
                begin = previous_closed[0]
                before = significant[begin-1][2] if begin else b""
                if re.fullmatch(rb"[A-Za-z_]\w*", before):
                    name = before.decode()
                    kind = "control" if before in (b"if", b"for", b"while", b"switch", b"catch") else "function"
            elif at and significant[at-1][2] == b"struct":
                kind = "struct"
            node = {"id": identity("config-structure", [b64(path), token["evidence"]["byte_start"]]),
                    "kind": kind, "name": name, "byte_start": token["evidence"]["byte_start"], "byte_end": None,
                    "parent_id": stack[-1]["id"] if stack else None, "condition_ids": token["condition_ids"]}
            nodes.append(node)
            stack.append(node)
            statement_start = at+1
        elif value == b"}":
            if not stack:
                raise Refusal("CONFIG_IR_STRUCTURE", "unmatched brace")
            stack.pop()["byte_end"] = token["evidence"]["byte_end"]
            statement_start = at+1
        elif value == b";" and not parentheses:
            start = significant[statement_start][1]["evidence"]["byte_start"] if statement_start <= at else token["evidence"]["byte_start"]
            nodes.append({"id": identity("config-statement", [b64(path), start, token["evidence"]["byte_end"]]),
                          "kind": "statement", "name": None, "byte_start": start, "byte_end": token["evidence"]["byte_end"],
                          "parent_id": stack[-1]["id"] if stack else None, "condition_ids": token["condition_ids"]})
            statement_start = at+1
    if stack or parentheses:
        raise Refusal("CONFIG_IR_STRUCTURE", "unclosed control/function structure")
    return nodes


def validate_ir(snapshot, ir):
    path = unb64(ir["path_bytes_base64"])
    data = snapshot.read(path)
    require(sha(data) == ir["source_sha256"] and len(data) == ir["source_byte_count"], "BAD_HASH", "config IR source")
    cursor, ids = 0, set()
    for t in ir["tokens"]:
        e = t["evidence"]
        require(t["id"] not in ids and e["byte_start"] == cursor and cursor < e["byte_end"] <= len(data), "CONFIG_IR_COVERAGE", "missing/duplicate/overlap")
        ids.add(t["id"])
        raw = data[cursor:e["byte_end"]]
        require(e == token_evidence(snapshot, path, cursor, e["byte_end"]), "BAD_EVIDENCE", "config token")
        require(t["id"] == identity("guarded-directive" if t["kind"] == "directive" else "guarded-token", [b64(path), cursor]), "BAD_EVIDENCE", "token identity")
        if t["kind"] != "directive":
            require(unb64(t["value_bytes_base64"]) == raw, "BAD_EVIDENCE", "token value")
            match = LEXER.fullmatch(raw)
            require(match is not None and match.lastgroup == t["kind"] and t["name"] is None, "BAD_EVIDENCE", "lexical kind")
        cursor = e["byte_end"]
    require(cursor == len(data), "CONFIG_IR_COVERAGE", "tail bytes")
    # Separate line/directive oracle, independent of the token partition.
    expected = [[a, b, name, b64(value)] for a, b, name, value in oracle_directives(data)]
    actual = [[t["evidence"]["byte_start"], t["evidence"]["byte_end"], t["name"], t["value_bytes_base64"]] for t in ir["tokens"] if t["kind"] == "directive"]
    require(actual == expected, "CONFIG_IR_DIRECTIVE_MISMATCH", "ordered directives")
    active, prior = [], []
    for t in ir["tokens"]:
        expected_guards = active[:-1] if t["kind"] == "directive" and t["name"] in ("elif", "else") else active
        require(t["condition_ids"] == expected_guards, "CONDITION_MISMATCH", t["id"])
        if t["kind"] == "directive":
            if t["name"] in ("if", "ifdef", "ifndef"):
                active.append(t["id"]); prior.append([t["id"]])
            elif t["name"] in ("elif", "else"):
                require(t.get("prior_ids") == prior[-1], "CONDITION_MISMATCH", "prior branches")
                active[-1] = t["id"]; prior[-1].append(t["id"])
            elif t["name"] == "endif":
                active.pop(); prior.pop()
    require(not active, "CONDITION_MISMATCH", "unclosed source guard")
    nodes = {n["id"]: n for n in ir["structural_nodes"]}
    require(ir["structural_nodes"] == structure(ir["tokens"], path), "CONFIG_IR_STRUCTURE", "complete ordered structural ledger")
    require(ir["condition_ids"] == [t["id"] for t in ir["tokens"] if t["kind"] == "directive" and t["name"] in ("if", "ifdef", "ifndef", "elif", "else")], "CONDITION_MISMATCH", "complete condition ledger")
    require(len(nodes) == len(ir["structural_nodes"]), "DUPLICATE_ID", "config structure")
    for n in nodes.values():
        require(0 <= n["byte_start"] < n["byte_end"] <= len(data), "BAD_SPAN", "config structure")
        if n["parent_id"]:
            parent = nodes.get(n["parent_id"])
            require(parent is not None and parent["byte_start"] <= n["byte_start"] and n["byte_end"] <= parent["byte_end"], "CONFIG_IR_STRUCTURE", "parent range")
    return {"source_bytes_covered": cursor, "token_occurrences": len(ir["tokens"]), "functions": sum(n["kind"] == "function" for n in nodes.values()),
            "controls": sum(n["kind"] == "control" for n in nodes.values()), "statements": sum(n["kind"] == "statement" for n in nodes.values())}


def project(ir, profile, snapshot, generated_path):
    if not profile.get("provider_closure", {}).get("closed"):
        raise Refusal("CONFIG_PROVIDER_CLOSURE_REQUIRED", "unconfigured inputs cannot default missing macros to false", 20)
    env = {k: dict(v) for k, v in profile["macro_states"].items()}
    path = unb64(ir["path_bytes_base64"])
    source = snapshot.read(path)
    directives = [t for t in ir["tokens"] if t["kind"] == "directive"]
    guard_id = None
    if len(directives) > 2 and directives[0]["name"] == "ifndef" and directives[1]["name"] == "define" and directives[-1]["name"] == "endif":
        guard_name = unb64(directives[0]["value_bytes_base64"]).decode().strip()
        if unb64(directives[1]["value_bytes_base64"]).split()[0].decode() == guard_name:
            guard_id = directives[0]["id"]
    selected, trace, dependency_edges = [], [], []
    stack = []
    output, output_map, output_offset = [], [], 0
    def emit(content, token_id, operation):
        nonlocal output_offset
        output.append(content)
        output_map.append({"source_token_id": token_id, "output_byte_start": output_offset,
                           "output_byte_end": output_offset+len(content), "operation": operation})
        output_offset += len(content)
    if guard_id:
        emit(b"#pragma once\n", guard_id, "source-include-guard-to-pragma-once")
    def state():
        return all(x["active"] for x in stack)
    for token in ir["tokens"]:
        raw = unb64(token["evidence"]["raw_bytes_base64"])
        if token["kind"] != "directive":
            if state():
                emit(raw, token["id"], "source-fragment"); selected.append(token["id"])
            continue
        name = token["name"]
        value = unb64(token["value_bytes_base64"]).decode("ascii").strip()
        if name in ("if", "ifdef", "ifndef", "elif", "else"):
            parent = all(x["active"] for x in (stack[:-1] if name in ("elif", "else") else stack))
            eligible = parent and (not stack[-1]["taken"] if name in ("elif", "else") else True)
            if not eligible:
                own = False
            elif token["id"] == guard_id or name == "else":
                own = True
            elif name in ("ifdef", "ifndef"):
                defined = env.get(value, {}).get("defined")
                own = None if defined is None else not defined if name == "ifndef" else defined
            else:
                own = expression_truth(value, env)
            if own is None:
                raise Refusal("CONFIG_PROFILE_REQUIRED", token["id"]+": "+value, 20)
            active = eligible and own
            if name in ("elif", "else"):
                stack[-1]["active"] = active; stack[-1]["taken"] |= active
            else:
                stack.append({"active": active, "taken": active})
            trace.append({"directive_id": token["id"], "expression": value, "active": active, "consumed": eligible, "evidence": token["evidence"]})
        elif name == "endif":
            stack.pop()
        elif state():
            if name == "define":
                m = re.match(r"([A-Za-z_]\w*)(.*)", value, re.S)
                if not m:raise Refusal("CONFIG_IR_SYNTAX", "bad define")
                env[m[1]] = {"defined": True, "value": m[2].strip()}
            elif name == "undef":
                env[value] = {"defined": False, "value": None}
            if name == "include":
                match = re.fullmatch(r'"([^"\n]+)"', value)
                if match:
                    target64, resolution = resolve(snapshot, path, match[1].encode())
                    if resolution != "resolved_static":raise Refusal("CONFIG_INCLUDE_UNRESOLVED", value, 20)
                    target = unb64(target64).decode()
                    if target == "src/config.h":
                        rewritten = "config.h"
                    else:
                        rewritten = posixpath.relpath(target, posixpath.dirname(generated_path))
                    replacement = ('#include "'+rewritten+'"\n').encode()
                    emit(replacement, token["id"], "resolved-relative-include")
                    dependency_edges.append({"directive_id": token["id"], "original_literal": match[1], "target_path": target, "rendered_literal": rewritten,
                                             "role": "derived-config" if target == "src/config.h" else "unmodified-original-header; host/build dependency not adopted"})
                else:
                    emit(raw, token["id"], "source-directive")
                    dependency_edges.append({"directive_id": token["id"], "original_literal": value, "target_path": None, "rendered_literal": value, "role": "external-system-header; preprocessing-neutral validation stub only"})
            else:
                emit(raw, token["id"], "source-directive")
            selected.append(token["id"])
    if stack:raise Refusal("CONFIG_IR_SYNTAX", "unclosed projection")
    return {"bytes": b"".join(output), "output_map": output_map, "selected_token_ids": selected, "condition_trace": trace,
            "include_edges": dependency_edges, "source_sha256": sha(source), "generated_path": generated_path}
