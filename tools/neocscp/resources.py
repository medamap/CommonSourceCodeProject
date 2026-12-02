"""Boss ruling 2026-11-22: one attributed label set, plain resource rendering.

Origin, syntactic applicability, semantic ownership and finalization are separate.
Existing integers are quoted; no allocation or universal rounding is performed.
"""

import copy
import math
import re
from collections import Counter, defaultdict

from .canonical import Refusal, b64, canonical, identity, sha, unb64
from .source import Snapshot
from .validate import oracle_directives, require


RESOURCE = b"src/res/resource.h"
USE_SUFFIXES = (b".cpp", b".h", b".rc", b".txt", b".gradle", b".vcxproj", b".c", b".mm")


def literal_integer(expression):
    if re.fullmatch(r"(?:0[xX][0-9a-fA-F]+|[0-9]+)", expression):
        return int(expression, 16 if expression.lower().startswith("0x") else 10)
    return None


def token_evidence(snapshot, path, start, end):
    e = snapshot.entries[path]
    blob = snapshot.read(path)
    return {"path_bytes_base64": b64(path), "blob_oid": e["blob_oid"], "sha256": e["sha256"],
            "byte_start": start, "byte_end": end, "line_start": blob.count(b"\n", 0, start)+1,
            "line_end": blob.count(b"\n", 0, end-1)+1, "occurrence": start,
            "raw_bytes_base64": b64(blob[start:end])}


def use_blobs(snapshot):
    for path, entry in sorted(snapshot.entries.items()):
        if path == RESOURCE or path.split(b"/", 1)[0] not in (b"src", b"androidstudio", b"vc++2017"):
            continue
        if entry["mode"] not in ("100644", "100755") or not path.lower().endswith(USE_SUFFIXES):
            continue
        blob = snapshot.read(path)
        if b"\0" not in blob:
            yield path, blob


def lint_resources(root, bundle, dataset_kind="observed-source"):
    snapshot = Snapshot(root, bundle["manifest"]["source_commit"])
    rows = [r for r in bundle["records"] if unb64(r["evidence"]["path_bytes_base64"]) == RESOURCE]
    definitions = [r for r in rows if r["kind"] == "macro-definition"]
    conditions = [copy.deepcopy(r) for r in rows if r["kind"] == "condition"]
    symbols = {r["name"] for r in definitions}
    uses = defaultdict(list)
    for path, blob in use_blobs(snapshot):
        for match in re.finditer(rb"[A-Za-z_][A-Za-z_0-9]*", blob):
            name = match[0].decode("ascii")
            if name in symbols:
                uses[name].append(token_evidence(snapshot, path, match.start(), match.end()))
    labels, label_index, groups = [], {}, []
    previous = None
    for r in definitions:
        expression = unb64(r["value_bytes_base64"]).decode("ascii")
        number = literal_integer(expression)
        if previous is None or r["condition_ids"] != previous["condition_ids"] or r["evidence"]["line_start"] != previous["evidence"]["line_end"] + 1:
            groups.append({"id": identity("resource-group", [r["id"]]), "definition_ids": [],
                           "basis": "contiguous-source-definitions-same-conditions", "quantum_hint": 10,
                           "quantum_authority": "boss-resource-ruling-20261122.md; observation only, no allocation",
                           "observed_minimum": None, "observed_maximum": None,
                           "observed_width": None, "start_residue_mod10": None})
        group = groups[-1]
        group["definition_ids"].append(r["id"])
        name = r["name"]
        if name not in label_index:
            label_index[name] = {"symbol": name, "definitions": [], "use_refs": uses[name],
                                 "use_scope": "lexical-token-occurrences-including-comments-and-strings", "semantic_owner": "unknown"}
            labels.append(label_index[name])
        annotation_refs = [c["id"] for c in conditions if c["id"] in r["condition_ids"] and b"Medamap" in unb64(c["evidence"]["raw_bytes_base64"])]
        label_index[name]["definitions"].append({"id": r["id"], "expression": expression,
                "integer_decimal": str(number) if number is not None else None,
                "condition_ids": r["condition_ids"][:], "evidence": copy.deepcopy(r["evidence"]),
                "origin": {"kind": "literal-source-declaration", "annotation_refs": annotation_refs, "history": "not-inferred"},
                "numbering_alignment": {"group_ref": group["id"], "rule_ref": "source-preserve-v1"},
                "label_role": "start-marker-spelling" if name.endswith("_MENU_START") else "end-marker-spelling" if name.endswith("_MENU_END") else "label",
                "finalization": {"state": "source-preserved" if not r["condition_ids"] and number is not None else "pending",
                                 "scope": "syntax-only", "approval_ref": None,
                                 "needs": (["applicability", "semantic-owner"] if r["condition_ids"] else []) + (["expression"] if number is None else [])}})
        previous = r
    by_id = {d["id"]: (label, d) for label in labels for d in label["definitions"]}
    for group in groups:
        nums = [int(by_id[r][1]["integer_decimal"]) for r in group["definition_ids"] if by_id[r][1]["integer_decimal"] is not None]
        if nums:
            group.update(observed_minimum=str(min(nums)), observed_maximum=str(max(nums)),
                         observed_width=str(max(nums)-min(nums)+1), start_residue_mod10=nums[0] % 10)
    series = defaultdict(list)
    for label in labels:
        m = re.fullmatch(r"(.+?)([0-9]+)", label["symbol"])
        if m:
            for d in label["definitions"]:
                if d["integer_decimal"] is not None:
                    series[(m[1], tuple(d["condition_ids"]))].append((d, int(m[2])))
    series_rows = []
    for (prefix, conds), values in series.items():
        if len(values) < 2:
            continue
        numbers = [int(d["integer_decimal"]) for d, _ in values]
        differences = [abs(b-a) for a, b in zip(numbers, numbers[1:])]
        series_rows.append({"prefix": prefix, "condition_ids": list(conds), "definition_ids": [d["id"] for d, _ in values],
                            "observed_value_step_gcd": str(math.gcd(*differences)),
                            "observed_suffixes": [str(n) for _, n in values], "observed_values": [str(n) for n in numbers],
                            "start_residue_mod10": numbers[0] % 10, "interpretation": "syntactic-series-only; no ownership or reserved-width inference"})
    diagnostics = []
    for label in labels:
        defs = label["definitions"]
        if len(defs) > 1:
            diagnostics.append({"code": "CONDITIONAL_SAME_SYMBOL_DIFFERENT_VALUES" if len({d["expression"] for d in defs}) > 1 else "REPEATED_SYMBOL",
                                "definition_ids": [d["id"] for d in defs], "detail": label["symbol"]})
    equalities = defaultdict(list)
    for label, d in by_id.values():
        if d["integer_decimal"] is not None:
            equalities[d["integer_decimal"]].append((label, d))
    for value, matches in equalities.items():
        if len(matches) < 2:
            continue
        same_conditions = len({tuple(d["condition_ids"]) for _, d in matches}) == 1
        primary = [label for label, d in matches if d["label_role"] == "label"]
        code = "BOUNDARY_MARKER_EQUALITY" if same_conditions and len(primary) == 1 else "CONDITIONAL_VALUE_OVERLAP" if not same_conditions else "NUMERIC_ALIAS_OR_COLLISION_UNRESOLVED"
        diagnostics.append({"code": code, "definition_ids": [d["id"] for _, d in matches], "detail": "literal integer " + value})
    return {"schema_version": "0.1.0-resource-labels", "dataset_kind": dataset_kind,
            "source_manifest_digest": bundle["manifest"]["declared_input_digest"],
            "source": copy.deepcopy(next(e for e in bundle["manifest"]["entries"] if unb64(e["path_bytes_base64"]) == RESOURCE)), "conditions": conditions,
            "labels": labels, "groups": groups, "series": series_rows,
            "numbering_rule": {"id": "source-preserve-v1", "quantum_hint": 10,
                               "basis": "boss rule plus observed groups/series; preserve every source expression",
                               "new_resource_integers_allocated": [], "rounding_performed": False},
            "diagnostics": diagnostics}


def validate_resources(root, bundle, labelset):
    """Independent raw definition tuples, occurrence multiset and use scanner."""
    from pathlib import Path
    from jsonschema import Draft202012Validator
    from .canonical import strict_load
    schema = strict_load((Path(__file__).parent / "schemas/resource-labels.schema.json").read_bytes())
    Draft202012Validator.check_schema(schema)
    error = next(Draft202012Validator(schema).iter_errors(labelset), None)
    if error:
        raise Refusal("RESOURCE_SCHEMA_MISMATCH", f"{list(error.path)}: {error.message}", 10)
    require(labelset["source_manifest_digest"] == bundle["manifest"]["declared_input_digest"], "STALE_RESOURCE_INPUT", "manifest digest")
    snapshot = Snapshot(root, bundle["manifest"]["source_commit"])
    require(labelset["source"] == next(e for e in bundle["manifest"]["entries"] if unb64(e["path_bytes_base64"]) == RESOURCE), "BAD_EVIDENCE", "resource source entry")
    expected = []
    for start, end, command, raw in oracle_directives(snapshot.read(RESOURCE)):
        if command == "define":
            m = re.fullmatch(rb"([A-Za-z_]\w*)(.*)", raw, re.S)
            require(m is not None, "UNSUPPORTED_SYNTAX", "resource macro")
            expected.append([m[1].decode(), m[2].strip().decode(), start, end])
    actual = []
    names, ids, uses = set(), set(), {}
    source_records = {r["id"]: r for r in bundle["records"]}
    groups = {g["id"]: g for g in labelset["groups"]}
    require(len(groups) == len(labelset["groups"]), "DUPLICATE_ID", "resource group")
    for label in labelset["labels"]:
        require(label["symbol"] not in names, "DUPLICATE_ID", label["symbol"])
        names.add(label["symbol"])
        actual_uses = []
        for e in label["use_refs"]:
            path = unb64(e["path_bytes_base64"])
            entry = snapshot.entries.get(path)
            require(entry is not None and entry["kind"] == "blob", "BAD_EVIDENCE", label["symbol"])
            blob = snapshot.read(path)
            a, b = e["byte_start"], e["byte_end"]
            require(0 <= a < b <= len(blob) and e["blob_oid"] == entry["blob_oid"] and e["sha256"] == entry["sha256"] and e["occurrence"] == a and e["line_start"] == blob.count(b"\n", 0, a)+1 and e["line_end"] == blob.count(b"\n", 0, b-1)+1 and unb64(e["raw_bytes_base64"]) == blob[a:b] == label["symbol"].encode(), "BAD_EVIDENCE", label["symbol"])
            actual_uses.append([b64(path), e["byte_start"], e["byte_end"]])
        uses[label["symbol"]] = Counter(canonical(u) for u in actual_uses)
        for d in label["definitions"]:
            require(d["id"] not in ids, "DUPLICATE_ID", d["id"])
            ids.add(d["id"])
            e = d["evidence"]
            actual.append([label["symbol"], d["expression"], e["byte_start"], e["byte_end"]])
            r = source_records.get(d["id"])
            require(r is not None and r["kind"] == "macro-definition" and r["name"] == label["symbol"] and e == r["evidence"] and d["condition_ids"] == r["condition_ids"], "BAD_EVIDENCE", d["id"])
            number = literal_integer(d["expression"])
            require(d["integer_decimal"] == (str(number) if number is not None else None), "RESOURCE_VALUE_CHANGED", d["id"])
            group = groups.get(d["numbering_alignment"]["group_ref"])
            require(group is not None and d["id"] in group["definition_ids"] and d["numbering_alignment"]["rule_ref"] == "source-preserve-v1", "DANGLING_REFERENCE", d["id"])
            expected_state = "source-preserved" if not d["condition_ids"] and number is not None else "pending"
            require(d["finalization"]["state"] == expected_state and d["finalization"]["approval_ref"] is None, "UNAPPROVED_FINALIZATION", d["id"])
            expected_needs = (["applicability", "semantic-owner"] if d["condition_ids"] else []) + (["expression"] if number is None else [])
            require(d["finalization"]["needs"] == expected_needs, "UNAPPROVED_FINALIZATION", d["id"])
            role = "start-marker-spelling" if label["symbol"].endswith("_MENU_START") else "end-marker-spelling" if label["symbol"].endswith("_MENU_END") else "label"
            require(d["label_role"] == role, "RESOURCE_ROLE_MISMATCH", d["id"])
            annotations = [c for c in d["condition_ids"] if b"Medamap" in unb64(source_records[c]["evidence"]["raw_bytes_base64"])]
            require(d["origin"]["annotation_refs"] == annotations, "RESOURCE_ORIGIN_MISMATCH", d["id"])
    require(Counter(canonical(r) for r in actual) == Counter(canonical(r) for r in expected), "RESOURCE_MULTIPLICITY_MISMATCH", "all original definition tuples")
    expected_uses = defaultdict(Counter)
    # Separate matching strategy: a single symbol alternation with token
    # boundaries rather than the generator's identifier/membership scanner.
    pattern = re.compile(rb"\b(?:" + b"|".join(re.escape(n.encode()) for n in sorted(names, key=lambda n: (-len(n), n))) + rb")\b") if names else None
    for path, entry in sorted(snapshot.entries.items()):
        if path == RESOURCE or path.split(b"/", 1)[0] not in (b"src", b"androidstudio", b"vc++2017") or entry["mode"] not in ("100644", "100755") or not path.lower().endswith(USE_SUFFIXES):
            continue
        blob = snapshot.read(path)
        if b"\0" in blob or pattern is None:
            continue
        for m in pattern.finditer(blob):
            expected_uses[m[0].decode()][canonical([b64(path), m.start(), m.end()])] += 1
    for name in names:
        require(uses[name] == expected_uses[name], "RESOURCE_USE_MISMATCH", name)
    expected_conditions = [r for r in bundle["records"] if unb64(r["evidence"]["path_bytes_base64"]) == RESOURCE and r["kind"] == "condition"]
    require(labelset["conditions"] == expected_conditions, "CONDITION_MISMATCH", "resource conditions")
    require(Counter(d for g in labelset["groups"] for d in g["definition_ids"]) == Counter(ids), "RESOURCE_MULTIPLICITY_MISMATCH", "group membership")
    all_defs = {d["id"]: d for label in labelset["labels"] for d in label["definitions"]}
    source_order = sorted(all_defs.values(), key=lambda d: d["evidence"]["byte_start"])
    expected_groups, prior = [], None
    for d in source_order:
        if prior is None or d["condition_ids"] != prior["condition_ids"] or d["evidence"]["line_start"] != prior["evidence"]["line_end"]+1:
            expected_groups.append([])
        expected_groups[-1].append(d["id"])
        prior = d
    require([g["definition_ids"] for g in labelset["groups"]] == expected_groups, "RESOURCE_GROUP_MISMATCH", "source adjacency and condition tuples")
    for group in labelset["groups"]:
        require(group["definition_ids"], "RESOURCE_GROUP_MISMATCH", group["id"])
        nums = [int(all_defs[r]["integer_decimal"]) for r in group["definition_ids"] if all_defs[r]["integer_decimal"] is not None]
        if nums:
            require((group["observed_minimum"], group["observed_maximum"], group["observed_width"], group["start_residue_mod10"]) == (str(min(nums)), str(max(nums)), str(max(nums)-min(nums)+1), nums[0] % 10), "RESOURCE_ALIGNMENT_MISMATCH", group["id"])
    expected_series = defaultdict(list)
    for label in labelset["labels"]:
        prefix = label["symbol"].rstrip("0123456789")
        suffix = label["symbol"][len(prefix):]
        if suffix:
            for d in label["definitions"]:
                if d["integer_decimal"] is not None:
                    expected_series[(prefix, tuple(d["condition_ids"]))].append((d["id"], str(int(suffix))))
    expected_series = {k: v for k, v in expected_series.items() if len(v) > 1}
    actual_series = {(s["prefix"], tuple(s["condition_ids"])): s for s in labelset["series"]}
    require(len(actual_series) == len(labelset["series"]) and actual_series.keys() == expected_series.keys(), "RESOURCE_SERIES_MISMATCH", "series membership")
    for key, values in expected_series.items():
        series = actual_series[key]
        require(series["definition_ids"] == [v[0] for v in values] and series["observed_suffixes"] == [v[1] for v in values], "RESOURCE_SERIES_MISMATCH", key[0])
        numbers = [int(all_defs[v[0]]["integer_decimal"]) for v in values]
        require(series["observed_values"] == [str(n) for n in numbers] and series["observed_value_step_gcd"] == str(math.gcd(*(abs(b-a) for a, b in zip(numbers, numbers[1:])))) and series["start_residue_mod10"] == numbers[0]%10, "RESOURCE_ALIGNMENT_MISMATCH", key[0])
    require(labelset["numbering_rule"]["new_resource_integers_allocated"] == [] and labelset["numbering_rule"]["rounding_performed"] is False, "RESOURCE_VALUE_CHANGED", "allocation prohibited")
    return {"symbols": len(names), "definitions": len(actual), "use_occurrences": sum(sum(c.values()) for c in uses.values()),
            "source_tuple_fidelity": "exact", "ownership_inferred": False, "integers_allocated": []}


def tri_and(values):
    return False if False in values else None if None in values else True


def expression_truth(expression, macros):
    """Restricted C boolean grammar, with explicit unknown, never eval()."""
    pattern = re.compile(r"\s*(defined|[A-Za-z_]\w*|0[xX][0-9a-fA-F]+|[0-9]+|&&|\|\||!|\(|\))")
    tokens, pos = [], 0
    while pos < len(expression):
        match = pattern.match(expression, pos)
        if not match:
            return None
        tokens.append(match[1])
        pos = match.end()
    at = 0
    def atom():
        nonlocal at
        if at >= len(tokens):
            raise ValueError("missing operand")
        token = tokens[at]
        at += 1
        if token == "!":
            value = atom()
            return None if value is None else not value
        if token == "(":
            value = disjunction()
            if at >= len(tokens) or tokens[at] != ")":
                raise ValueError("missing close")
            at += 1
            return value
        if token == "defined":
            paren = at < len(tokens) and tokens[at] == "("
            if paren:
                at += 1
            if at >= len(tokens) or not re.fullmatch(r"[A-Za-z_]\w*", tokens[at]):
                raise ValueError("missing macro")
            name = tokens[at]
            at += 1
            if paren:
                if at >= len(tokens) or tokens[at] != ")":
                    raise ValueError("missing close")
                at += 1
            return macros.get(name, {}).get("defined")
        number = literal_integer(token)
        if number is not None:
            return bool(number)
        macro = macros.get(token)
        if macro is None:
            return None
        if macro["defined"] is False:
            return False
        value = literal_integer(macro.get("value") or "")
        return bool(value) if value is not None else None
    def conjunction():
        nonlocal at
        value = atom()
        while at < len(tokens) and tokens[at] == "&&":
            at += 1
            value = tri_and([value, atom()])
        return value
    def disjunction():
        nonlocal at
        value = conjunction()
        while at < len(tokens) and tokens[at] == "||":
            at += 1
            other = conjunction()
            value = True if value is True or other is True else None if value is None or other is None else False
        return value
    try:
        result = disjunction()
        return result if at == len(tokens) else None
    except (ValueError, KeyError, TypeError):
        return None


def render_plain(labelset, profile):
    """Return plain header + per-symbol provenance, or concrete blockers.

    No I/O here. A caller must independently validate input and enforce the
    publication transaction. Fixture profiles never become production policy.
    """
    from pathlib import Path
    from jsonschema import Draft202012Validator
    from .canonical import strict_load
    profile_schema = strict_load((Path(__file__).parent / "schemas/resource-profile.schema.json").read_bytes())
    error = next(Draft202012Validator(profile_schema).iter_errors(profile), None)
    if error:
        raise Refusal("RESOURCE_PROFILE_INVALID", f"{list(error.path)}: {error.message}", 10)
    from .adjudication import validate_profile_adjudication
    validate_profile_adjudication(labelset, profile)
    scope = profile.get("scope")
    if scope not in ("fixture-only", "production") or labelset["dataset_kind"] == "fixture-only" and scope != "fixture-only":
        raise Refusal("FIXTURE_POLICY_FORBIDDEN", "fixture-only data is not a production approval", 20)
    conditions = {c["id"]: c for c in labelset["conditions"]}
    macros = profile.get("macro_states", {})
    decisions = profile.get("finalization_decisions", {})
    resolved = {}
    def condition(cid):
        if cid in resolved:
            return resolved[cid]
        c = conditions[cid]
        value = unb64(c["value_bytes_base64"]).decode("ascii").strip()
        if c["name"] in ("ifdef", "ifndef"):
            truth = macros.get(value, {}).get("defined")
            if c["name"] == "ifndef" and truth is not None:
                truth = not truth
        elif c["name"] == "else":
            truth = True
        else:
            truth = expression_truth(value, macros)
        preceding = [condition(p) for p in c["branch_prior_ids"]]
        resolved[cid] = tri_and([truth, *[condition(p) for p in c["condition_ids"]], *[None if v is None else not v for v in preceding]])
        return resolved[cid]
    selected, blockers = [], []
    for label in labelset["labels"]:
        for d in label["definitions"]:
            decision = decisions.get(d["id"])
            explicit_action = decision.get("action") if decision and decision.get("scope") == "production" and d["finalization"]["state"] == "pending" else None
            state = explicit_action == "include" if explicit_action in ("include", "exclude") else tri_and([condition(c) for c in d["condition_ids"]])
            reasons = []
            if state is None:
                reasons.append("unknown-condition")
            if d["integer_decimal"] is None:
                reasons.append("nonliteral-expression")
            # Source-preserved unconditional labels need no invented owner.
            # The boss ruling authorizes the render mechanism, but does not
            # classify mixed guarded Android/Neo labels for product adoption.
            if scope == "production" and d["finalization"]["state"] == "pending":
                if not decision or decision.get("scope") != "production" or decision.get("source_sha256") != labelset["source"]["sha256"] or decision.get("state") != "approved" or decision.get("semantic_owner") not in ("android", "neo", "legacy") or not decision.get("approval_ref"):
                    reasons.append("pending-finalization")
                elif decision.get("action") == "exclude":
                    state = False
                    reasons = []
                elif decision.get("action") == "include":
                    # Explicit semantic applicability may supersede a guard;
                    # it cannot alter the original expression or integer.
                    state = True
                    reasons = [r for r in reasons if r != "unknown-condition"]
                elif decision.get("action") != "retain-source-conditioned":
                    reasons.append("invalid-finalization-action")
            if reasons:
                blockers.append({"symbol": label["symbol"], "definition_id": d["id"], "evidence": d["evidence"],
                                 "condition_ids": d["condition_ids"], "reasons": reasons,
                                 "use_refs": label["use_refs"]})
            elif state:
                selected.append((label, d))
    if blockers:
        return {"code": "RESOURCE_DECISION_REQUIRED", "exit_code": 20, "blockers": blockers, "files": {}}
    names, numbers = set(), defaultdict(list)
    for label, d in selected:
        if label["symbol"] in names:
            raise Refusal("DUPLICATE_ACTIVE_SYMBOL", label["symbol"], 10)
        names.add(label["symbol"])
        effective = decisions.get(d["id"], {}).get("rendered_expression", d["expression"])
        numbers[str(literal_integer(effective))].append((label, d))
    for number, rows in numbers.items():
        ordinary = [label["symbol"] for label, d in rows if d["label_role"] == "label"]
        if len(ordinary) > 1:
            aliases = profile.get("approved_alias_sets", [])
            allowed = [sorted(a["symbols"]) for a in aliases if a["scope"] == scope and a["source_sha256"] == labelset["source"]["sha256"] and a["approval_ref"]]
            if sorted(ordinary) not in allowed:
                raise Refusal("TRUE_NUMERIC_COLLISION", number + ": " + ",".join(ordinary), 10)
    header = "// Generated from source facts and explicitly cited finalization decisions.\n#pragma once\n"
    provenance = []
    for label, d in selected:
        expression = decisions.get(d["id"], {}).get("rendered_expression", d["expression"])
        header += f"#define {label['symbol']} {expression}\n"
        provenance.append({"symbol": label["symbol"], "expression": expression, "definition_id": d["id"],
                           "source_expression": d["expression"], "origin": decisions.get(d["id"], {}).get("origin", "literal-source-declaration"),
                           "effective_value_rule": "adjudicated-rf-41405" if expression != d["expression"] else "source-preserve-v1",
                           "condition_resolution": "adjudication-override" if d["id"] in decisions else "source-unconditional" if not d["condition_ids"] else "profile-evaluated",
                           "source_evidence": d["evidence"], "numbering_alignment": d["numbering_alignment"],
                           "decision_ref": decisions.get(d["id"], {}).get("approval_ref"), "resolved_condition_ids": d["condition_ids"]})
    return {"code": "PLAIN_RESOURCE_RENDERED", "exit_code": 0, "blockers": [],
            "files": {"src/res/resource.h": header.encode("ascii")}, "symbol_provenance": provenance,
            "profile_scope": scope, "identity": {k: profile[k] for k in ("platform", "frontend", "machine")},
            "profile_digest": sha(canonical(profile)), "labelset_digest": sha(canonical(labelset))}
