"""Pinned real adjudication, read-only input and in-memory output checks."""

import copy
import re
import unittest
from pathlib import Path

from tools.neocscp.canonical import Refusal, canonical, sha, strict_load
from tools.neocscp.adjudication import finalize_catalog, validate_finalization, make_profile, SOURCE_SHA
from tools.neocscp.resources import render_plain
from tools.neocscp.resource_validation import validate_plain_output
from tools.neocscp.pipeline import production_gate


class AdjudicationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = Path(__file__).resolve().parents[3]
        cls.labels = strict_load((cls.root / "persistent/resource-labels/labels.json").read_bytes())
        cls.catalog = finalize_catalog(cls.root, cls.labels)
        cls.profile = make_profile(cls.labels, cls.catalog, cls.root)
        cls.rendered = render_plain(cls.labels, cls.profile)

    def test_exact_filter_medamap_and_metadata_output(self):
        self.assertEqual(validate_finalization(self.labels, self.catalog)["definitions_finalized"], 82)
        checks = validate_plain_output(self.labels, self.profile, self.rendered)
        self.assertEqual(checks["rendered_symbols"], 736)
        header = self.rendered["files"]["src/res/resource.h"]
        output = dict((a.decode(), b.decode()) for a, b in re.findall(rb"^#define (\w+) (\d+)$", header, re.M))
        expected = {"ID_FILTER_MENU_START": "41401", "ID_FILTER_NONE": "41401", "ID_FILTER_BLUR": "41402",
                    "ID_FILTER_RGB": "41403", "ID_FILTER_GREEN": "41404", "ID_FILTER_RF": "41405",
                    "ID_FILTER_DOT": "41410", "ID_FILTER_SUPERIMPOSE": "41411", "ID_FILTER_MENU_END": "41412"}
        self.assertEqual({k: v for k, v in output.items() if k.startswith("ID_FILTER_")}, expected)
        medamap = [d for d in self.catalog["decisions"] if d["origin"] == "medamap-android"]
        self.assertEqual(len(medamap), 64)
        self.assertTrue(all(output[d["symbol"]] == d["source_expression"] for d in medamap))
        self.assertFalse(any(k.startswith("_APS_") for k in output))
        metadata = [d for d in self.catalog["decisions"] if d["origin"] == "apstudio-editor-metadata"]
        self.assertEqual(sorted(d["source_expression"] for d in metadata), ["1003", "108", "215", "45154", "45600"])
        self.assertNotRegex(header, rb"#(?:if|elif|else|endif)")

    def test_rf_source_and_limited_authority_are_preserved(self):
        rf = next(p for p in self.rendered["symbol_provenance"] if p["symbol"] == "ID_FILTER_RF")
        self.assertEqual((rf["source_expression"], rf["expression"], rf["origin"]), ("41402", "41405", "win32-rf-original-41402"))
        self.assertTrue(rf["decision_ref"].endswith("#Q1"))
        self.assertEqual(sha((self.root / "src/res/resource.h").read_bytes()), SOURCE_SHA)
        self.assertFalse(self.catalog["usage_alignment_safety_certified"])
        self.assertEqual(self.catalog["usage_alignment_followup"], "TEM-0053")

    def test_catalog_rf_other_values_missing_duplicate_and_origin_rejected(self):
        for kind in ("rf", "other-value", "missing", "duplicate", "origin", "metadata", "medamap"):
            with self.subTest(kind=kind):
                c = copy.deepcopy(self.catalog)
                if kind == "rf":
                    next(d for d in c["decisions"] if d["symbol"] == "ID_FILTER_RF")["rendered_expression"] = "41406"
                elif kind == "other-value":
                    next(d for d in c["decisions"] if d["symbol"] == "ID_FILTER_GREEN")["rendered_expression"] = "41405"
                elif kind == "missing":
                    c["decisions"].pop()
                elif kind == "duplicate":
                    c["decisions"].append(copy.deepcopy(c["decisions"][0]))
                elif kind == "origin":
                    next(d for d in c["decisions"] if d["origin"] == "medamap-android")["origin"] = "unknown"
                elif kind == "metadata":
                    next(d for d in c["decisions"] if d["origin"] == "apstudio-editor-metadata")["action"] = "include"
                else:
                    next(d for d in c["decisions"] if d["origin"] == "medamap-android")["action"] = "exclude"
                with self.assertRaises(Refusal):
                    validate_finalization(self.labels, c)

    def test_rf_and_unrelated_number_tampering_in_plain_output_rejected(self):
        for before, after in ((b"ID_FILTER_RF 41405", b"ID_FILTER_RF 41402"), (b"ID_RESET 40001", b"ID_RESET 40002")):
            result = copy.deepcopy(self.rendered)
            result["files"]["src/res/resource.h"] = result["files"]["src/res/resource.h"].replace(before, after)
            with self.assertRaises(Refusal):
                validate_plain_output(self.labels, self.profile, result)

    def test_frontend_identity_macro_omission_and_headless_generation_rejected(self):
        result = copy.deepcopy(self.rendered)
        result["identity"]["frontend"] = "headless"
        with self.assertRaises(Refusal):
            validate_plain_output(self.labels, self.profile, result)
        for change in ("frontend", "macro"):
            p = copy.deepcopy(self.profile)
            if change == "frontend":
                p["frontend"] = "headless"
            else:
                p["macro_states"] = {}
            with self.assertRaises(Refusal):
                render_plain(self.labels, p)
        with self.assertRaises(Refusal) as cm:
            production_gate(self.root, {}, "wasm", "x1turbo", frontend="headless")
        self.assertEqual(cm.exception.code, "FRONTEND_GENERATION_NOT_AUTHORIZED")

    def test_adjudication_determinism_and_no_unknown_false(self):
        self.assertEqual(canonical(finalize_catalog(self.root, self.labels)), canonical(self.catalog))
        self.assertEqual(self.profile["macro_states"], {"__ANDROID__": {"defined": False, "value": None}})
        self.assertEqual({r["name"] for r in self.profile["macro_inventory"]}, {"__ANDROID__", "APSTUDIO_INVOKED", "APSTUDIO_READONLY_SYMBOLS"})
        self.assertTrue(all(not r["resource_consumed"] for r in self.profile["macro_inventory"]))
        self.assertEqual(self.catalog["target_axes"]["frontend"], ["gui", "headless"])
        self.assertFalse(self.catalog["headless_generation_authorized"])


if __name__ == "__main__":
    unittest.main()
