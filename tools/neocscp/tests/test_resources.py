"""Resource ruling tests. Every policy below is fixture-only unless testing
an unconditional source-preserving publication into a disposable repository.
No fixture is installed into persistent/ or NeoCSCP/ in the real checkout.
"""

import copy
import re
import unittest
from pathlib import Path

from tools.neocscp.canonical import Refusal, b64, canonical, unb64
from tools.neocscp.pipeline import build, production_gate, save_resource_labels, atomic_new_tree
from tools.neocscp.resources import lint_resources, validate_resources, render_plain, expression_truth
from tools.neocscp.resource_validation import validate_plain_output, truth
from test_foundation import Fixture


def profile(scope="fixture-only", **states):
    return {"scope": scope, "platform": "fixture-only", "frontend": "gui", "machine": "fixture-only",
            "macro_states": {key: {"defined": value, "value": "1" if value else None} for key, value in states.items()},
            "finalization_decisions": {}, "approved_alias_sets": []}


class ResourceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fixture = Fixture()
        # The fixture deliberately includes a repeated SAME macro for the
        # general foundation tests. Resource rendering must reject it. A second
        # source-preserving fixture tests a valid conditional source projection.
        cls.fixture.write("src/res/resource.h", b'''#define ID_MENU_START 101
#define ID_ONE 101
#define ID_TWO 102
#define ID_MENU_END 102

#if defined(__ANDROID__) // fixture-only annotation
#define ID_FILTER_NONE 41401
#define ID_FILTER_RGB 41403
#else
#define ID_FILTER_NONE 41403
#define ID_FILTER_RGB 41401
#endif

#define ID_SERIES0 121
#define ID_SERIES1 122
#define ID_SERIES2 123
''')
        cls.fixture.call("add", "src/res/resource.h")
        cls.fixture.seal()
        cls.bundle = build(cls.fixture.root)
        cls.labels = lint_resources(cls.fixture.root, cls.bundle, "fixture-only")

    @classmethod
    def tearDownClass(cls):
        cls.fixture.close()

    def test_lint_exact_source_values_and_separate_finalization(self):
        checks = validate_resources(self.fixture.root, self.bundle, self.labels)
        self.assertEqual(checks["definitions"], 11)
        self.assertEqual(checks["integers_allocated"], [])
        codes = {d["code"] for d in self.labels["diagnostics"]}
        self.assertIn("BOUNDARY_MARKER_EQUALITY", codes)
        self.assertIn("CONDITIONAL_SAME_SYMBOL_DIFFERENT_VALUES", codes)
        self.assertEqual({l["semantic_owner"] for l in self.labels["labels"]}, {"unknown"})
        self.assertIn(1, {g["start_residue_mod10"] for g in self.labels["groups"]})
        self.assertTrue(any(s["observed_values"] == ["121", "122", "123"] for s in self.labels["series"]))

    def test_plain_conditional_projection_and_independent_provenance(self):
        for defined, expected_none, expected_rgb in ((True, "41401", "41403"), (False, "41403", "41401")):
            p = profile(__ANDROID__=defined)
            result = render_plain(self.labels, p)
            self.assertEqual(result["exit_code"], 0)
            header = result["files"]["src/res/resource.h"]
            self.assertIn(f"#define ID_FILTER_NONE {expected_none}\n".encode(), header)
            self.assertIn(f"#define ID_FILTER_RGB {expected_rgb}\n".encode(), header)
            self.assertFalse(re.search(rb"#(?:if|else|endif)", header))
            self.assertEqual(validate_plain_output(self.labels, p, result)["independent_selection"], "exact")

    def test_unknown_never_false_or_omitted(self):
        result = render_plain(self.labels, profile())
        self.assertEqual(result["exit_code"], 20)
        self.assertEqual(result["files"], {})
        self.assertEqual({b["symbol"] for b in result["blockers"]}, {"ID_FILTER_NONE", "ID_FILTER_RGB"})
        self.assertTrue(all("unknown-condition" in b["reasons"] for b in result["blockers"]))

    def test_fixture_cannot_be_promoted_by_scope_change(self):
        with self.assertRaises(Refusal) as cm:
            render_plain(self.labels, profile("production", __ANDROID__=True))
        self.assertEqual(cm.exception.code, "FIXTURE_POLICY_FORBIDDEN")

    def test_condition_resolution_does_not_infer_semantic_owner(self):
        labels = copy.deepcopy(self.labels)
        labels["dataset_kind"] = "observed-source"
        p = profile("production", __ANDROID__=True)
        result = render_plain(labels, p)
        self.assertEqual(result["exit_code"], 20)
        self.assertTrue(all("pending-finalization" in b["reasons"] for b in result["blockers"]))

    def test_render_mutation_same_count_duplicate_and_provenance_rejected(self):
        p = profile(__ANDROID__=True)
        good = render_plain(self.labels, p)
        mutations = [lambda r: r["files"].update({"src/res/resource.h": r["files"]["src/res/resource.h"].replace(b"ID_TWO 102", b"FAKE_ID 102")}),
                     lambda r: r["files"].update({"src/res/resource.h": r["files"]["src/res/resource.h"] + b"#define ID_ONE 101\n"}),
                     lambda r: r["symbol_provenance"].pop(),
                     lambda r: r["files"].update({"src/res/resource.h": r["files"]["src/res/resource.h"] + b"#if 1\n#endif\n"})]
        for mutate in mutations:
            result = copy.deepcopy(good)
            mutate(result)
            with self.assertRaises(Refusal):
                validate_plain_output(self.labels, p, result)

    def test_labelset_tampering_rejected(self):
        mutations = [lambda l: l["labels"].pop(),
                     lambda l: l["labels"].append(copy.deepcopy(l["labels"][0])),
                     lambda l: l["labels"][0]["definitions"][0].update(expression="999"),
                     lambda l: l["labels"][0]["definitions"][0]["finalization"].update(state="approved"),
                     lambda l: l["groups"][0].update(start_residue_mod10=9),
                     lambda l: l.update(source_manifest_digest="0"*64)]
        for mutate in mutations:
            labels = copy.deepcopy(self.labels)
            mutate(labels)
            with self.assertRaises(Refusal):
                validate_resources(self.fixture.root, self.bundle, labels)

    def test_true_collision_and_duplicate_symbol_are_rejected(self):
        p = profile(__ANDROID__=True)
        labels = copy.deepcopy(self.labels)
        row = next(l for l in labels["labels"] if l["symbol"] == "ID_TWO")
        row["definitions"][0]["expression"] = "101"
        row["definitions"][0]["integer_decimal"] = "101"
        with self.assertRaises(Refusal) as cm:
            render_plain(labels, p)
        self.assertEqual(cm.exception.code, "TRUE_NUMERIC_COLLISION")
        labels = copy.deepcopy(self.labels)
        labels["labels"][0]["definitions"].append(copy.deepcopy(labels["labels"][0]["definitions"][0]))
        with self.assertRaises(Refusal) as cm:
            render_plain(labels, p)
        self.assertEqual(cm.exception.code, "DUPLICATE_ACTIVE_SYMBOL")

    def test_unconditional_source_publication_is_not_blanket_blocked(self):
        fixture = Fixture()
        try:
            fixture.write("src/res/resource.h", b"#define FIXTURE_ONLY_ORIGINAL 121\n")
            fixture.call("add", "src/res/resource.h")
            fixture.seal()
            bundle = build(fixture.root)
            # No pending conditional ownership/profile decisions are needed for
            # this exact original integer. This is a disposable repo, not boss
            # approval for any real symbol in the project.
            result = production_gate(fixture.root, bundle, "fixture-only", "fixture-only", frontend="gui")
            self.assertEqual(result["exit_code"], 0)
            output = fixture.root / "NeoCSCP/src/fixture-only/fixture-only/src/res/resource.h"
            original = output.read_bytes()
            self.assertIn(b"#define FIXTURE_ONLY_ORIGINAL 121\n", original)
            self.assertFalse(result["adoption_performed"])
            with self.assertRaises(Refusal) as cm:
                production_gate(fixture.root, bundle, "fixture-only", "fixture-only", frontend="gui")
            self.assertEqual(cm.exception.code, "OUTPUT_EXISTS")
            self.assertEqual(output.read_bytes(), original)
        finally:
            fixture.close()

    def test_resource_store_single_labelset_and_no_overwrite(self):
        fixture = Fixture()
        try:
            bundle = build(fixture.root)
            result = save_resource_labels(fixture.root, bundle)
            self.assertEqual(result["path"], "persistent/resource-labels")
            target = fixture.root / "persistent/resource-labels/labels.json"
            original = target.read_bytes()
            with self.assertRaises(Refusal):
                save_resource_labels(fixture.root, bundle)
            self.assertEqual(target.read_bytes(), original)
            self.assertFalse((fixture.root / "NeoCSCP").exists())
        finally:
            fixture.close()

    def test_atomic_product_path_isolation_and_failure_preserves_outputs(self):
        fixture = Fixture()
        try:
            with self.assertRaises(Refusal):
                atomic_new_tree(fixture.root, ("NeoCSCP", "src", "..", "bad"), {}, lambda: None)
            with self.assertRaises(Refusal):
                atomic_new_tree(fixture.root, ("NeoCSCP", "src", "fixture-only", "bad"), {"../outside": b"bad"}, lambda: None)
            self.assertFalse((fixture.root / "NeoCSCP/src/fixture-only/bad").exists())
        finally:
            fixture.close()

    def test_ini_argument_facts_preserve_section_key_and_expressions(self):
        calls = [r for r in self.bundle["records"] if r["kind"] == "ini-profile-call"]
        self.assertEqual(len(calls), 2)
        roles = [(r["name"], unb64(r["value_bytes_base64"])) for r in self.bundle["records"] if r["kind"] == "ini-argument"]
        self.assertIn(("section", b'"Control"'), roles)
        self.assertIn(("key", b'"Enabled"'), roles)
        self.assertIn(("default-or-value", b"config.enabled"), roles)
        self.assertIn(("default-or-value", b"1"), roles)

    def test_three_valued_condition_truth_against_independent_oracle(self):
        states = {"A": {"defined": True, "value": "1"}, "B": {"defined": False, "value": None}, "ZERO": {"defined": True, "value": "0"}}
        for expr, expected in [("defined(A)", True), ("defined(B)", False), ("defined(MISSING)", None),
                               ("defined(A) || defined(MISSING)", True), ("defined(B) && defined(MISSING)", False),
                               ("!defined(B) && (A || ZERO)", True), ("A == 4", None)]:
            self.assertEqual(expression_truth(expr, states), expected)
            self.assertEqual(truth(expr, states), expected)


if __name__ == "__main__":
    unittest.main()
