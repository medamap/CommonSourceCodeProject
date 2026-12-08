"""Machine/config source extraction and bounded projection, fixture-only."""

import copy
import unittest

from tools.neocscp.canonical import Refusal, b64, canonical, unb64
from tools.neocscp.pipeline import build, prepare_target
from tools.neocscp.targets import target_identity, machine_binding, validate_binding, config_profile, config_inventory, validate_config_inventory, config_generation_plan, validate_target_schema
from test_foundation import Fixture, XML


HEADER = b'''#ifndef CONFIG_GUARD
#define CONFIG_GUARD
typedef struct {
#if defined(HAS_TENKEY)
 int keypad_mode;
#else
 int keypad_mode;
#endif
 bool enabled, full_speed;
 int slots[2][3];
} config_t;
#endif
'''
SOURCE = b'''#include "config.h"
config_t config;
void initialize_config() {
 memset(&config, 0, sizeof(config_t));
#if defined(HAS_TENKEY)
 config.keypad_mode = 17;
#else
 config.keypad_mode = -('Z');
#endif
 config.enabled = true;
 const char *trap = "config.fake = 99;";
}
'''


class TargetTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fixture = Fixture()
        cls.fixture.write("vc++2017/real.vcxproj", XML.replace(b"</Project>", b"<ItemDefinitionGroup><ClCompile><PreprocessorDefinitions>_REAL;%(PreprocessorDefinitions)</PreprocessorDefinitions></ClCompile></ItemDefinitionGroup></Project>"))
        cls.fixture.write("src/config.h", HEADER)
        cls.fixture.write("src/config.cpp", SOURCE)
        cls.fixture.call("add", "--all")
        cls.fixture.seal()
        cls.bundle = build(cls.fixture.root)
        cls.identity = target_identity("fixture-only", "gui", "real")
        cls.binding = machine_binding(cls.bundle, cls.identity)
        cls.resource_profile = {"scope": "fixture-only", **cls.identity, "macro_states": {"HAS_TENKEY": {"defined": True, "value": "1"}}}
        cls.profile = config_profile(cls.bundle, cls.binding, cls.resource_profile)
        cls.inventory = config_inventory(cls.fixture.root, cls.bundle, cls.identity, cls.profile)

    @classmethod
    def tearDownClass(cls):
        cls.fixture.close()

    def test_literal_binding_selector_and_name_provenance(self):
        result = validate_binding(self.fixture.root, self.bundle, self.binding)
        self.assertEqual(result["literal_selector_header_edges"], 1)
        self.assertEqual(self.binding["bindings"][0]["selector"], "_REAL")
        self.assertEqual(result["names_preserved_conditionally"], 2)
        self.assertFalse(result["effective_profile_claim"])
        with self.assertRaises(Refusal):
            machine_binding(self.bundle, target_identity("fixture-only", "gui", "REAL"))

    def test_binding_missing_header_and_name_tuple_tampering(self):
        for field in ("bindings", "name_definitions"):
            bad = copy.deepcopy(self.binding)
            bad[field].pop()
            with self.assertRaises(Refusal):
                validate_binding(self.fixture.root, self.bundle, bad)
        bad = copy.deepcopy(self.binding)
        bad["identity"]["frontend"] = "headless"
        with self.assertRaises(Refusal):
            validate_binding(self.fixture.root, self.bundle, bad)

    def test_config_multi_declarator_array_default_quote_trap_and_schema(self):
        checks = validate_config_inventory(self.fixture.root, self.bundle, self.inventory, self.profile)
        self.assertEqual(checks["field_declarations"], 5)
        self.assertEqual(checks["default_assignment_occurrences"], 3)
        self.assertNotIn("fake", [d["field"] for d in self.inventory["default_assignments"]])
        self.assertIn(b"-('Z')", [unb64(d["expression_bytes_base64"]) for d in self.inventory["default_assignments"]])
        for name, data in (("machine-binding", self.binding), ("config-profile", self.profile), ("config-inventory", self.inventory)):
            validate_target_schema(name, data)

    def test_scalar_projection_preserves_source_values_and_branches(self):
        result = config_generation_plan(self.bundle, self.inventory, self.profile)
        self.assertEqual(result["exit_code"], 0)
        h, cpp = result["files"]["src/config.h"], result["files"]["src/config.cpp"]
        self.assertIn(b"int slots[2][3];", h)
        self.assertEqual(h.count(b"int keypad_mode;"), 1)
        self.assertIn(b"config.keypad_mode = 17;", cpp)
        self.assertNotIn(b"99", cpp)
        self.assertNotIn(b"#if", h)
        self.assertFalse(result["policy_adoption_performed"])

    def test_unknown_is_preserved_and_refuses_before_output(self):
        profile = config_profile(self.bundle, self.binding, {"scope": "fixture-only", **self.identity, "macro_states": {}})
        inv = config_inventory(self.fixture.root, self.bundle, self.identity, profile)
        self.assertEqual(next(m for m in inv["macro_inventory"] if m["name"] == "HAS_TENKEY")["state"], "unknown")
        result = config_generation_plan(self.bundle, inv, profile)
        self.assertEqual((result["code"], result["files"]), ("CONFIG_PROFILE_REQUIRED", {}))

    def test_same_count_field_array_default_condition_and_macro_mutations(self):
        for kind in ("name", "array", "default", "condition", "macro", "duplicate"):
            inv = copy.deepcopy(self.inventory)
            if kind == "name":
                inv["declarations"][0]["name"] = "fake"
            elif kind == "array":
                next(d for d in inv["declarations"] if d["name"] == "slots")["array_expressions_bytes_base64"] = b64(b"[99][3]")
            elif kind == "default":
                inv["default_assignments"][0]["expression_bytes_base64"] = b64(b"99")
            elif kind == "condition":
                inv["default_assignments"][0]["condition_ids"] = []
            elif kind == "macro":
                inv["macro_inventory"][0]["state"] = "undefined"
            else:
                inv["declarations"][1] = copy.deepcopy(inv["declarations"][0])
            with self.subTest(kind=kind), self.assertRaises(Refusal):
                validate_config_inventory(self.fixture.root, self.bundle, inv, self.profile)

    def test_source_macro_positive_facts_without_windows_flag_adoption(self):
        states = self.profile["macro_states"]
        self.assertTrue(states["_REAL"]["defined"])
        self.assertEqual(states["CONFIG_NAME"]["value"], '"fixture"')
        self.assertNotIn("_WIN32", states)
        self.assertFalse(self.profile["unknown_as_false"])

    def test_prepare_target_is_atomic_and_frontend_aware(self):
        result = prepare_target(self.fixture.root, self.bundle, self.resource_profile)
        self.assertEqual(result["path"], "persistent_datas/neo/fixture-only/gui/real")
        root = self.fixture.root / result["path"]
        original = {f.name: f.read_bytes() for f in root.iterdir()}
        with self.assertRaises(Refusal):
            prepare_target(self.fixture.root, self.bundle, self.resource_profile)
        self.assertEqual(original, {f.name: f.read_bytes() for f in root.iterdir()})
        self.assertFalse((self.fixture.root / "NeoCSCP").exists())


if __name__ == "__main__":
    unittest.main()
