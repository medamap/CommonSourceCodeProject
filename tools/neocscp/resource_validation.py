"""Independent selection and output oracle for plain resource rendering."""

import ast
import re
from collections import Counter

from .canonical import Refusal, canonical, unb64


def truth(expression, macros):
    def replacement(match):
        name = match[1] or match[2]
        macro = macros.get(name)
        return "None" if macro is None else "True" if macro["defined"] else "False"
    expression = re.sub(r"\bdefined\s*(?:\(\s*([A-Za-z_]\w*)\s*\)|([A-Za-z_]\w*))", replacement, expression)
    def identifier(match):
        name = match[0]
        if name in ("True", "False", "None"):
            return name
        macro = macros.get(name)
        if macro is None:
            return "None"
        if not macro["defined"]:
            return "False"
        value = macro.get("value")
        if value is not None and re.fullmatch(r"[0-9]+", value):
            return "True" if int(value) else "False"
        return "None"
    expression = re.sub(r"\b[A-Za-z_]\w*\b", identifier, expression)
    expression = expression.replace("&&", " and ").replace("||", " or ")
    expression = re.sub(r"!(?!=)", " not ", expression).strip()
    try:
        tree = ast.parse(expression, mode="eval")
    except SyntaxError:
        return None
    def visit(node):
        if isinstance(node, ast.Constant):
            return None if node.value is None else bool(node.value) if type(node.value) in (bool, int) else None
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.Not):
            value = visit(node.operand)
            return None if value is None else not value
        if isinstance(node, ast.BoolOp):
            values = [visit(n) for n in node.values]
            if isinstance(node.op, ast.And):
                return False if False in values else None if None in values else True
            if isinstance(node.op, ast.Or):
                return True if True in values else None if None in values else False
        return None
    return visit(tree.body)


def validate_plain_output(labelset, profile, rendered):
    if rendered["exit_code"] != 0:
        raise Refusal("RESOURCE_RENDER_NOT_FINAL", rendered["code"], 20)
    conditions = {r["id"]: r for r in labelset["conditions"]}
    macros = profile["macro_states"]
    decisions = profile["finalization_decisions"]
    from .adjudication import validate_profile_adjudication
    validate_profile_adjudication(labelset, profile)
    if rendered.get("identity") != {k: profile[k] for k in ("platform", "frontend", "machine")}:
        raise Refusal("FRONTEND_IDENTITY_MISMATCH", "rendered platform/frontend/machine", 10)
    def active(cid):
        row = conditions[cid]
        text = unb64(row["value_bytes_base64"]).decode().strip()
        if row["name"] == "else":
            own = True
        elif row["name"] == "ifdef":
            own = macros.get(text, {}).get("defined")
        elif row["name"] == "ifndef":
            defined = macros.get(text, {}).get("defined")
            own = None if defined is None else not defined
        else:
            own = truth(text, macros)
        inputs = [own] + [active(p) for p in row["condition_ids"]]
        inputs += [None if active(p) is None else not active(p) for p in row["branch_prior_ids"]]
        return False if False in inputs else None if None in inputs else True
    expected = []
    for label in labelset["labels"]:
        for d in label["definitions"]:
            decision = decisions.get(d["id"])
            if decision and decision.get("scope") == "production" and d["finalization"]["state"] == "pending" and decision.get("action") in ("include", "exclude"):
                selected = decision["action"] == "include"
            else:
                states = [active(c) for c in d["condition_ids"]]
                selected = False if False in states else None if None in states else True
            if profile["scope"] == "production" and d["finalization"]["state"] == "pending":
                if not decision or decision.get("scope") != "production" or decision.get("state") != "approved" or decision.get("source_sha256") != labelset["source"]["sha256"] or not decision.get("approval_ref"):
                    raise Refusal("UNAPPROVED_FINALIZATION", d["id"], 20)
                if decision["action"] in ("include", "exclude"):
                    selected = decision["action"] == "include"
            if selected is None:
                raise Refusal("UNKNOWN_CONDITION", d["id"], 20)
            if selected:
                expression = decision.get("rendered_expression", d["expression"]) if decision else d["expression"]
                expected.append([label["symbol"], expression, d["id"], d["evidence"], d["numbering_alignment"],
                                 decision.get("approval_ref") if decision else None, d["condition_ids"]])
    definitions = {d["id"]: d for label in labelset["labels"] for d in label["definitions"]}
    for record in rendered["symbol_provenance"]:
        d = definitions.get(record["definition_id"])
        decision = decisions.get(record["definition_id"], {})
        if d is None or record.get("source_expression") != d["expression"] or record.get("origin") != decision.get("origin", "literal-source-declaration"):
            raise Refusal("RESOURCE_OUTPUT_PROVENANCE_MISMATCH", "original expression/origin", 10)
        rule = "adjudicated-rf-41405" if record["expression"] != d["expression"] else "source-preserve-v1"
        if record.get("effective_value_rule") != rule:
            raise Refusal("RESOURCE_OUTPUT_PROVENANCE_MISMATCH", "effective value rule", 10)
    header = rendered["files"]["src/res/resource.h"]
    if re.search(rb"^\s*#\s*(?:if|ifdef|ifndef|elif|else|endif)\b", header, re.M):
        raise Refusal("CONDITIONAL_OUTPUT_FORBIDDEN", "plain resource header required", 10)
    actual_defs = []
    for line in header.splitlines():
        if line.startswith(b"//") or line == b"#pragma once" or not line.strip():
            continue
        m = re.fullmatch(rb"#define ([A-Za-z_]\w*) (.+)", line)
        if not m:
            raise Refusal("PLAIN_RESOURCE_SYNTAX_MISMATCH", repr(line), 10)
        actual_defs.append([m[1].decode(), m[2].decode()])
    if Counter(canonical(x) for x in actual_defs) != Counter(canonical(x[:2]) for x in expected):
        raise Refusal("RESOURCE_OUTPUT_MULTIPLICITY_MISMATCH", "plain definition tuples", 10)
    provenance = [[p["symbol"], p["expression"], p["definition_id"], p["source_evidence"], p["numbering_alignment"], p["decision_ref"], p["resolved_condition_ids"]] for p in rendered["symbol_provenance"]]
    if Counter(canonical(x) for x in provenance) != Counter(canonical(x) for x in expected):
        raise Refusal("RESOURCE_OUTPUT_PROVENANCE_MISMATCH", "definition/attribute/rule tuples", 10)
    return {"rendered_symbols": len(expected), "plain_source": True, "independent_selection": "exact"}
