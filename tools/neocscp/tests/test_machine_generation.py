"""TEM-0238, pass 1: the generated artifacts of a machine are derived mechanically.

The tests guard the three facts the rework rests on:

  * the config of a machine is the plain (branch free) projection of the
    config sources of the core, resolved with the macro environment of that
    machine;
  * the generated config carries the device set of the machine (the core
    devices the own vcxproj of the machine compiles);
  * the projection reproduces the artifact that the approved M4 pipeline
    produced for x1turbo, so the generator is the same derivation and not a
    new one.
"""

import subprocess
import unittest
from pathlib import Path

from tools.neocscp.machine_generation import (
    DEVICE_HEADER_NAME,
    device_macro,
    evaluate_condition,
    generate_machine,
    render_device_header,
    resolve_conditionals,
    target_set,
)
from tools.neocscp.machine_plan import device_keys_of_sources, vcxproj_sources

ROOT = Path(__file__).resolve().parents[3]


class ConditionalResolverTest(unittest.TestCase):
    def test_the_conditions_of_the_core_are_evaluated_against_the_macro_table(self):
        macros = {"USE_TAPE": "1", "USE_SOUND_VOLUME": "7"}
        self.assertTrue(evaluate_condition("defined(USE_TAPE)", macros))
        self.assertFalse(evaluate_condition("defined(USE_CART)", macros))
        self.assertTrue(evaluate_condition("defined(USE_TAPE) || defined(USE_CART)", macros))
        self.assertFalse(evaluate_condition("defined(USE_TAPE) && defined(USE_CART)", macros))
        self.assertTrue(evaluate_condition("!defined(USE_CART)", macros))

    def test_the_projection_drops_the_inactive_branch(self):
        source = "#define A 1\n#if defined(A)\nint a = 1;\n#else\nint a = 2;\n#endif\n"
        plain, stats = resolve_conditionals(source, {"A": "1"})
        self.assertIn("int a = 1;", plain)
        self.assertNotIn("int a = 2;", plain)
        self.assertNotIn("#if", plain)
        self.assertEqual(stats["dropped_lines"], 1)


class GeneratedArtifactTest(unittest.TestCase):
    def test_the_target_set_is_the_vcxproj_set(self):
        targets = target_set(ROOT)
        self.assertEqual(len(targets), 132)
        self.assertEqual(targets, sorted(targets))

    def test_the_device_set_of_a_machine_comes_from_its_vcxproj(self):
        for machine in ("msx1", "x1turbo"):
            sources = vcxproj_sources(ROOT, machine)
            keys = device_keys_of_sources([s for s in sources if s.startswith("src/vm/")])
            header = ROOT / "NeoCSCP/src/wasm" / machine / "src" / DEVICE_HEADER_NAME
            self.assertTrue(header.is_file(), header)
            text = header.read_text(encoding="utf-8")
            for key in keys:
                self.assertIn(f"#define {device_macro(key)} 1", text)
            self.assertIn(f"#define NEO_MACHINE_DEVICE_COUNT {len(keys)}", text)

    def test_the_generated_config_of_a_machine_is_branch_free(self):
        import re

        directive = re.compile(r"^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b",
                               re.M)
        for machine in ("msx1", "x1turbo"):
            base = ROOT / "NeoCSCP/src/wasm" / machine / "src"
            for name in ("config.h", "config.cpp"):
                text = (base / name).read_text(encoding="utf-8")
                self.assertIsNone(directive.search(text),
                                  f"{machine}/{name} still has a conditional directive")

    def test_the_generated_config_carries_the_device_set(self):
        base = ROOT / "NeoCSCP/src/wasm/x1turbo/src"
        header = (base / "config.h").read_text(encoding="utf-8")
        self.assertIn(f'#include "{DEVICE_HEADER_NAME}"', header)

    def test_the_projection_reproduces_the_artifact_of_the_approved_pipeline(self):
        # The M4 pipeline produced the config of x1turbo; the generator of
        # this rework has to produce the same projection (the device set block
        # is the only addition).
        approved = subprocess.run(
            ["git", "show", "HEAD:NeoCSCP/src/wasm/x1turbo/src/config.h"],
            cwd=ROOT, capture_output=True, text=True, check=True).stdout
        generated = (ROOT / "NeoCSCP/src/wasm/x1turbo/src/config.h").read_text(
            encoding="utf-8")
        without_device_block = "\n".join(
            line for line in generated.splitlines()
            if "device set of the machine" not in line
            and f'#include "{DEVICE_HEADER_NAME}"' not in line
            and not line.startswith("// that the own vcxproj")
        )
        # the blank lines are not part of the projection (the device set block
        # adds one of them), the declarations are.
        self.assertEqual([line for line in without_device_block.splitlines() if line.strip()],
                         [line for line in approved.splitlines() if line.strip()])

    def test_the_generation_of_a_machine_reports_its_device_set(self):
        record = generate_machine(ROOT, "msx1", ROOT / "MewMew/Staging/TEM-0238/scratch/unit")
        self.assertEqual(record["status"], "success", record.get("reason"))
        self.assertTrue(record["device_count"] > 0)
        self.assertEqual(record["device_set"],
                         sorted(set(record["device_set"])))

    def test_the_device_header_lists_every_device_of_the_machine(self):
        text = render_device_header(["mb8877", "x1/iobus"], "a_machine")
        self.assertIn("#define NEO_MACHINE_DEVICE_MB8877 1", text)
        self.assertIn("#define NEO_MACHINE_DEVICE_X1_IOBUS 1", text)
        self.assertIn("#define NEO_MACHINE_DEVICE_COUNT 2", text)


if __name__ == "__main__":
    unittest.main()
