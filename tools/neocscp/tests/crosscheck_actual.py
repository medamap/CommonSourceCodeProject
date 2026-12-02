"""Read-only actual-input regression against accepted evidence, never a seed.

Usage: python -m tools.neocscp.tests.crosscheck_actual <review-bundle>
JSON on stdout; a failed exact comparison raises instead of claiming success.
"""

import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

from tools.neocscp.canonical import b64, canonical, sha, unb64, strict_load
from tools.neocscp.pipeline import load_bundle


def main(bundle_path):
    root = Path(__file__).resolve().parents[3]
    bundle = load_bundle(bundle_path)
    records = bundle["records"]
    index = {r["id"]: r for r in records}
    bypath = defaultdict(list)
    for r in records:
        bypath[unb64(r["evidence"]["path_bytes_base64"]).decode("utf-8")].append(r)
    def read(path):
        return json.loads((root / path).read_text())
    def compare(label, observed, expected, allow_source_drift=False):
        a = Counter(canonical(list(t)) for t in observed)
        b = Counter(canonical(list(t)) for t in expected)
        if a != b:
            change = {"label": label, "comparison": "baseline-source-drift-preserved", "accepted_occurrences": sum(b.values()), "current_occurrences": sum(a.values()),
                      "missing_occurrences": sum((b-a).values()), "additional_occurrences": sum((a-b).values()),
                      "missing_counter_digest": sha(canonical([[json.loads(x), n] for x, n in sorted((b-a).items())])),
                      "additional_counter_digest": sha(canonical([[json.loads(x), n] for x, n in sorted((a-b).items())])),
                      "missing_examples": [json.loads(x) for x in (b-a)][:4], "additional_examples": [json.loads(x) for x in (a-b)][:4]}
            if not allow_source_drift:
                raise AssertionError(change)
            return change
        return {"comparison": "exact-tuple-multiset", "occurrences": sum(a.values())}

    result = {"source_commit": bundle["manifest"]["source_commit"], "source_tree": bundle["manifest"]["source_tree"], "checks": {}}
    windows = read("datastore/m2/TEM-0012/windows.json")
    actual_projects = [(p,) for p in bypath if p.startswith("vc++2017/") and p.endswith(".vcxproj")]
    result["checks"]["windows_project_paths"] = compare("Windows paths", actual_projects, [(w["source"]["path"],) for w in windows], True)
    xml_count = 0
    changed_blobs, xml_drift = [], []
    for project in windows:
        source = project["source"]
        rows = bypath[source["path"]]
        if not all(r["evidence"]["blob_oid"] == source["oid"] and r["evidence"]["sha256"] == source["sha256"] for r in rows):
            changed_blobs.append({"path": source["path"], "accepted_oid": source["oid"], "current_oid": rows[0]["evidence"]["blob_oid"], "accepted_sha256": source["sha256"], "current_sha256": rows[0]["evidence"]["sha256"]})
        direct_text = {r["parent_ids"][0]: unb64(r["value_bytes_base64"]).decode() for r in rows if r["kind"] == "xml-text"}
        actual = [(r["name"], r["evidence"]["line_start"], r["attributes"],
                   [{"tag": index[p]["name"], "attrs": index[p]["attributes"]} for p in r["parent_ids"]], direct_text.get(r["id"], ""))
                  for r in rows if r["kind"] == "xml-node"]
        expected = [(n["tag"], n["line"], n["attrs"], n["ancestors"], n["text"]) for n in project["nodes"]]
        check = compare(source["path"], actual, expected, True)
        if check["comparison"] != "exact-tuple-multiset":
            xml_drift.append(check)
        xml_count += len(actual)
    result["checks"]["windows_xml_nodes_and_ancestors"] = {"comparison": "accepted-projection-compared-to-current-raw-parse", "current_occurrences_in_accepted_paths": xml_count,
                                                            "source_blobs_unchanged": len(windows)-len(changed_blobs), "source_blob_changes": changed_blobs, "declaration_drift": xml_drift}

    resource_path = "src/res/resource.h"
    observed = [(r["name"], unb64(r["value_bytes_base64"]).decode(), r["evidence"]["line_start"])
                for r in bypath[resource_path] if r["kind"] == "macro-definition"]
    raw_resource_defs = read("datastore/m4/TEM-0026/resource-definitions.json")
    expected = [(r["symbol"], re.sub(r"\s*//.*$", "", r["expression"]), r["line"]) for r in raw_resource_defs]
    result["checks"]["resource_definitions"] = compare("resource definitions", observed, expected)
    result["checks"]["resource_definitions"]["comment_normalization"] = "C expression excludes trailing // comment; original comment bytes remain in source evidence"
    result["checks"]["resource_definitions"]["definitions_with_trailing_comment"] = sum("//" in r["expression"] for r in raw_resource_defs)
    result["checks"]["resource_owner_unknown"] = all(r["semantic_owner"] == "unknown" and r["approval_ref"] is None for r in bypath[resource_path])

    selectors = read("datastore/m2/TEM-0012/selectors.json")
    dispatches = []
    for r in bypath["src/vm/vm.h"]:
        if r["kind"] == "include":
            conditions = [index[c] for c in r["condition_ids"]]
            candidates = [c for c in conditions if c["name"] == "ifdef"]
            if candidates:
                c = candidates[-1]
                dispatches.append((unb64(c["value_bytes_base64"]).decode(), unb64(r["target_path_bytes_base64"]).decode(), c["evidence"]["line_start"]))
    result["checks"]["vm_dispatch"] = compare("VM selector/header/line", dispatches, [(key, value["vm_h"]["header"], value["vm_h"]["selector_line"]) for key, value in selectors.items()], True)
    result["checks"]["jr200_missing_preserved"] = any(r["resolution"] == "missing_local" and r["target_path_bytes_base64"] == b64(b"src/vm/jr200/jr200.h") for r in bypath["src/vm/vm.h"])

    android = read("datastore/m2/TEM-0012/android.json")
    flavors = [r for r in bypath["androidstudio/app/build.gradle"] if r["kind"] == "gradle-block" and r["parent_ids"] and index[r["parent_ids"][-1]]["name"] == "productFlavors"]
    result["checks"]["android_flavor_ids"] = compare("literal flavors", [(r["name"],) for r in flavors], [(a["id"],) for a in android], True)
    actual_refs, expected_refs = [], []
    for item in android:
        p = item["fragment"]["path"]
        rows = bypath[p]
        actual_refs.extend((p, r["evidence"]["line_start"], unb64(r["value_bytes_base64"]).decode(), unb64(r["target_path_bytes_base64"]).decode(), r["resolution"] == "resolved_static") for r in rows if r["kind"] == "cmake-source-reference")
        expected_refs.extend((p, r["line"], r["literal"], r["target"], r["exists"]) for r in item["references"])
    result["checks"]["android_fragment_references"] = compare("fragment reference tuple/multiset", actual_refs, expected_refs, True)
    result["checks"]["android_missing_references"] = sum(not row[-1] for row in actual_refs)
    result["checks"]["windows_missing_references"] = sum(r["resolution"] == "missing_local" for r in records if unb64(r["evidence"]["path_bytes_base64"]).startswith(b"vc++2017/") and r["kind"].startswith("xml-reference-"))
    result["checks"]["missing_menu_targets"] = sorted(unb64(r["target_path_bytes_base64"]).decode() for r in records if r["kind"] == "cmake-source-reference" and r["resolution"] == "missing_local" and b"/menu/" in unb64(r["target_path_bytes_base64"]))

    accepted_refs = read("datastore/m2/TEM-0011/rc-asset-references.json")
    old = Counter((r["source"], r["line"], r["id"], r["kind"], r["literal"], r["target"]) for r in accepted_refs)
    new = Counter((p, r["evidence"]["line_start"], r["attributes"]["symbol"], r["attributes"]["resource_kind"], unb64(r["value_bytes_base64"]).decode(), unb64(r["target_path_bytes_base64"]).decode()) for p, rows in bypath.items() for r in rows if r["kind"] == "rc-asset")
    # This is a lexical-profile comparison, not an equality gate: the old survey
    # covers only its stated narrow pattern. Report every difference explicitly.
    result["checks"]["rc_accepted_profile_comparison"] = {"accepted": sum(old.values()), "current": sum(new.values()), "missing_from_current": list((old-new).elements()), "additional_current": list((new-old).elements())}
    result["checks"]["rc_accepted_profile_comparison"]["note"] = "M2 is a fixed older input tree. Changes remain explicit; the independent current-input validator is the fidelity authority."
    label_path = root / "persistent/resource-labels/labels.json"
    if label_path.exists():
        labels = strict_load(label_path.read_bytes())
        actual_use_set = {(label["symbol"], unb64(e["path_bytes_base64"]).decode(), e["line_start"])
                          for label in labels["labels"] for e in label["use_refs"]}
        accepted_uses = read("datastore/m4/TEM-0026/resource-uses.json")
        result["checks"]["resource_uses_accepted_line_projection"] = compare("resource use symbol/path/line", sorted(actual_use_set), [(r["symbol"], r["file"], r["line"]) for r in accepted_uses])
        result["checks"]["resource_raw_use_occurrences"] = sum(len(label["use_refs"]) for label in labels["labels"])
        result["checks"]["resource_use_projection_note"] = "accepted TEM-0026 is unique symbol per line; new label set retains every token occurrence before this comparison projection"
    assert result["checks"]["jr200_missing_preserved"]
    assert result["checks"]["resource_owner_unknown"]
    result["status"] = "current-input-validated-with-explicit-accepted-baseline-comparison"
    result["limits"] = "比較は構文と来歴のみ。235 symbol/1278意味行/priority223/14 unknown、owner/default/migration の承認ではない。"
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main(sys.argv[1])
