"""Pinned Q1-Q4/RF decision, kept separate from immutable source facts.

The canonical catalog is a small finalization document referencing the one raw
label set by hash. It does not duplicate the large source/use inventory.
"""

import re
from pathlib import Path

from .canonical import Refusal, canonical, sha, unb64


AUTHORITY_PATH = "datastore/m4/TEM-0049/adjudication-mint-20261122.md"
AUTHORITY_SHA = "0dfb3f28a83218617ac7ad8868d1fb196d7a408dbd2a5fe53137b120f355e4bc"
SOURCE_SHA = "5ed9cc659e0e4e87fc8d21c23648af25875825184fa00b753b4e03e9e982eeed"
FILTER = {"ID_FILTER_MENU_START": "41401", "ID_FILTER_NONE": "41401", "ID_FILTER_BLUR": "41402",
          "ID_FILTER_RGB": "41403", "ID_FILTER_GREEN": "41404", "ID_FILTER_RF": "41405",
          "ID_FILTER_DOT": "41410", "ID_FILTER_SUPERIMPOSE": "41411", "ID_FILTER_MENU_END": "41412"}


def authority(root=None):
    root = Path(root) if root is not None else Path(__file__).resolve().parents[2]
    content = (root / AUTHORITY_PATH).read_bytes()
    if sha(content) != AUTHORITY_SHA:
        raise Refusal("ADJUDICATION_CHANGED", AUTHORITY_PATH, 20)
    return content


def citation(section):
    return {"path": AUTHORITY_PATH, "sha256": AUTHORITY_SHA, "section": section}


def finalize_catalog(root, labelset):
    authority(root)
    if labelset["dataset_kind"] != "observed-source" or labelset["source"]["sha256"] != SOURCE_SHA:
        raise Refusal("ADJUDICATION_SOURCE_MISMATCH", "Q1-Q4 only authorize the captured original resource.h", 20)
    decisions = []
    counts = {"Q1": 0, "Q2": 0, "Q3": 0}
    for label in labelset["labels"]:
        for d in label["definitions"]:
            if d["finalization"]["state"] != "pending":
                continue
            name, line = label["symbol"], d["evidence"]["line_start"]
            if 388 <= line <= 401 and name in FILTER:
                section = "Q1"
                include = line <= 395 or name == "ID_FILTER_RF"
                value = FILTER[name] if include else d["expression"]
                origin = "win32-rf-original-41402" if name == "ID_FILTER_RF" else "android-filter" if line <= 395 else "non-android-filter-alternative"
            elif 742 <= line <= 813:
                section, include, value, origin = "Q2", True, d["expression"], "medamap-android"
            elif 820 <= line <= 827 and name.startswith("_APS_NEXT_"):
                section, include, value, origin = "Q3", False, d["expression"], "apstudio-editor-metadata"
            else:
                raise Refusal("UNADJUDICATED_RESOURCE", name + ":" + str(line), 20)
            counts[section] += 1
            decisions.append({"definition_id": d["id"], "symbol": name, "source_expression": d["expression"],
                              "rendered_expression": value, "action": "include" if include else "exclude",
                              "origin": origin, "semantic_owner": "neo" if include else "legacy",
                              "authorization": citation(section), "finalization": "adjudicated"})
    if counts != {"Q1": 13, "Q2": 64, "Q3": 5}:
        raise Refusal("ADJUDICATION_COVERAGE_MISMATCH", str(counts), 20)
    return {"schema_version": "0.2.0-resource-finalization", "scope": "production",
            "base_labelset_sha256": sha(canonical(labelset)), "source_sha256": SOURCE_SHA,
            "authorization": citation("Q1-Q4+RF"),
            "target_axes": {"platform": "all-neo-platforms", "frontend": ["gui", "headless"], "machine": "all-machines"},
            "headless_generation_authorized": False, "decisions": decisions,
            "limited_numeric_changes": [{"symbol": "ID_FILTER_RF", "original": "41402", "rendered": "41405", "authorization": citation("Q1/RF")}],
            "usage_alignment_safety_certified": False, "usage_alignment_followup": "TEM-0053"}


def validate_finalization(labelset, catalog, root=None):
    """Independent interpretation: table from the pinned ruling, raw origins.

    Does not call finalize_catalog, and does not accept a general number waiver.
    """
    from jsonschema import Draft202012Validator
    from .canonical import strict_load
    schema = strict_load((Path(__file__).parent / "schemas/resource-finalization.schema.json").read_bytes())
    error = next(Draft202012Validator(schema).iter_errors(catalog), None)
    if error:
        raise Refusal("FINALIZATION_SCHEMA_MISMATCH", f"{list(error.path)}: {error.message}", 10)
    doc = authority(root).decode("utf-8")
    table = dict(re.findall(r"^\| (ID_FILTER_[A-Z_]+) \| ([0-9]+) \|", doc, re.M))
    if len(table) != 9 or table.get("ID_FILTER_RF") != "41405":
        raise Refusal("ADJUDICATION_CHANGED", "Q1 table", 20)
    if catalog["base_labelset_sha256"] != sha(canonical(labelset)) or catalog["source_sha256"] != labelset["source"]["sha256"]:
        raise Refusal("STALE_FINALIZATION", "source/labelset digest", 20)
    if labelset["source"]["sha256"] != SOURCE_SHA:
        raise Refusal("ADJUDICATION_SOURCE_MISMATCH", "original resource hash", 20)
    expected = {}
    for label in labelset["labels"]:
        for d in label["definitions"]:
            if d["finalization"]["state"] != "pending":
                continue
            name, line = label["symbol"], d["evidence"]["line_start"]
            if name in table and 387 < line < 403:
                section = "Q1"
                included = line < 396 or name.endswith("_RF")
                expr = table[name] if included else d["expression"]
                origin = "win32-rf-original-41402" if name.endswith("_RF") else "android-filter" if line < 396 else "non-android-filter-alternative"
            elif 741 < line < 814:
                section, included, expr, origin = "Q2", True, d["expression"], "medamap-android"
                guard = next((c for c in labelset["conditions"] if c["id"] in d["condition_ids"] and c["evidence"]["line_start"] == 741), None)
                if guard is None or b"Medamap" not in unb64(guard["evidence"]["raw_bytes_base64"]):
                    raise Refusal("MEDAMAP_ORIGIN_MISSING", d["id"], 10)
            elif name.startswith("_APS_NEXT_") and line >= 820:
                section, included, expr, origin = "Q3", False, d["expression"], "apstudio-editor-metadata"
            else:
                raise Refusal("UNADJUDICATED_RESOURCE", d["id"], 20)
            expected[d["id"]] = {"definition_id": d["id"], "symbol": name, "source_expression": d["expression"],
                                 "rendered_expression": expr, "action": "include" if included else "exclude", "origin": origin,
                                 "semantic_owner": "neo" if included else "legacy", "authorization": citation(section), "finalization": "adjudicated"}
    actual = {d["definition_id"]: d for d in catalog["decisions"]}
    if len(actual) != len(catalog["decisions"]) or actual != expected:
        raise Refusal("ADJUDICATION_DECISION_MISMATCH", "exact definition/action/value/origin/authority tuples", 10)
    changes = [d for d in actual.values() if d["action"] == "include" and d["source_expression"] != d["rendered_expression"]]
    if len(changes) != 1 or (changes[0]["symbol"], changes[0]["source_expression"], changes[0]["rendered_expression"]) != ("ID_FILTER_RF", "41402", "41405"):
        raise Refusal("UNAUTHORIZED_NUMBER_CHANGE", "only RF41402 ->41405 is authorized", 10)
    return {"definitions_finalized": len(actual), "filter": 13, "medamap": 64, "metadata": 5, "limited_numeric_change": "ID_FILTER_RF:41402->41405"}


def make_profile(labelset, catalog, root=None):
    validate_finalization(labelset, catalog, root)
    decision_map = {}
    for d in catalog["decisions"]:
        decision_map[d["definition_id"]] = {"scope": "production", "state": "approved", "source_sha256": SOURCE_SHA,
                "semantic_owner": d["semantic_owner"], "action": d["action"],
                "approval_ref": AUTHORITY_PATH + "#" + d["authorization"]["section"],
                "rendered_expression": d["rendered_expression"], "origin": d["origin"]}
    return {"scope": "production", "platform": "wasm", "frontend": "gui", "machine": "x1turbo",
            "macro_states": {"__ANDROID__": {"defined": False, "value": None}},
            "macro_evidence": {"__ANDROID__": {"authorization": citation("Q4"), "scope": "wasm target", "effect": "explicitly undefined; resource adopted by Q1-Q3 rather than guard inference"}},
            "macro_inventory": [{"name": "__ANDROID__", "state": "undefined", "resource_consumed": False, "reason": "Q4; Q1/Q2 explicitly supersede resource source guards"},
                                {"name": "APSTUDIO_INVOKED", "state": "not-consumed", "resource_consumed": False, "reason": "Q3 explicitly excludes editor metadata"},
                                {"name": "APSTUDIO_READONLY_SYMBOLS", "state": "not-consumed", "resource_consumed": False, "reason": "Q3 explicitly excludes editor metadata"}],
            "finalization_decisions": decision_map, "approved_alias_sets": [], "adjudication": catalog}


def validate_profile_adjudication(labelset, profile):
    catalog = profile.get("adjudication")
    if catalog is None:
        if any("rendered_expression" in d for d in profile["finalization_decisions"].values()):
            raise Refusal("UNAUTHORIZED_NUMBER_CHANGE", "effective expression requires pinned adjudication", 10)
        return
    validate_finalization(labelset, catalog)
    expected = make_profile(labelset, catalog)
    # This first production profile is an explicit ruling, not a profile family
    # or an approval of all fourteen existing unknown configurations.
    if profile != expected:
        raise Refusal("ADJUDICATED_PROFILE_MISMATCH", "wasm/gui/x1turbo profile and exact decision/macro provenance", 10)


def signature_inventory(snapshot):
    from .resources import token_evidence
    refs = []
    for path, entry in sorted(snapshot.entries.items()):
        if path.startswith(b"src/") and entry["mode"] in ("100644", "100755") and path.lower().endswith((b".cpp", b".h", b".c", b".mm", b".rc")):
            data = snapshot.read(path)
            for match in re.finditer(rb"\bMedamap\b", data):
                refs.append(token_evidence(snapshot, path, match.start(), match.end()))
    return {"scope": "literal Medamap signatures in tracked source; absence does not prove authorship", "source_commit": snapshot.commit,
            "boss_identity_authority": citation("Q2"), "occurrences": refs}
