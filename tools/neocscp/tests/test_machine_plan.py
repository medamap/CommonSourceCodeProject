"""TEM-0234 / TEM-0238: the machine plan of the batch build is derived mechanically.

The regression condition of TEM-0234 is that the x1turbo build keeps working
exactly as before: the plan of x1turbo must yield the source list, the
definitions and the config of the fixed x1turbo procedure, and the canonical
machine list must be the 122 emulators of readme.txt.

TEM-0238 corrects two rules of that plan:

  * the silent fallback to the legacy config translation unit is abolished:
    a machine without generated artifacts has no plan at all;
  * a frontend file that adapts per machine through defines is compiled for
    every machine: a text scan must not drop it.
"""

import unittest
from pathlib import Path

from tools.neocscp.machine_plan import (
    PlanError,
    _generated_config,
    build_machine_plan,
    device_keys_of_sources,
    readme_machines,
    resolve_canonical_machines,
    vcxproj_definitions,
    vcxproj_sources,
)
from tools.neocscp.mac_app_bundle import (
    MAC_MM_SOURCES,
    MAC_NEO_SOURCES,
    X1TURBO_CORE_SOURCES,
    mac_machine_plan,
)

ROOT = Path(__file__).resolve().parents[3]


class CanonicalMachineListTest(unittest.TestCase):
    def test_readme_has_the_canonical_machine_count(self):
        entries = readme_machines(ROOT)
        self.assertEqual(len(entries), 122)

    def test_every_readme_entry_resolves_to_one_build_target(self):
        rows = resolve_canonical_machines(ROOT)
        self.assertEqual(len(rows), 122)
        unresolved = [row for row in rows if row["status"] != "resolved"]
        self.assertEqual(unresolved, [])
        targets = [row["machine"] for row in rows]
        self.assertEqual(len(set(targets)), 122)

    def test_the_resolved_targets_exist_as_vcxproj(self):
        for row in resolve_canonical_machines(ROOT):
            project = ROOT / "vc++2017" / f"{row['machine']}.vcxproj"
            self.assertTrue(project.is_file(), project)


class MachinePlanTest(unittest.TestCase):
    def test_x1turbo_compat_is_the_only_mb8877_source(self):
        plan = mac_machine_plan(ROOT, "x1turbo")
        self.assertEqual(set(plan.core_sources), set(X1TURBO_CORE_SOURCES))
        self.assertEqual(plan.defines,
                         ["-D_X1TURBO=1", "-D_MB8877_COMPAT=1", "-D_ftprintf=fprintf", "-DNEO_MAC_GENERATED_CONFIG=1"])
        self.assertEqual(plan.bridge_defines,
                         ["-D_X1TURBO=1", "-D_MB8877_COMPAT=1", "-DNEO_MAC_GENERATED_CONFIG=1"])
        self.assertEqual(plan.config.mode, "generated")
        self.assertEqual(plan.config.source, "NeoCSCP/src/wasm/x1turbo/src/config.cpp")
        self.assertEqual(plan.config.include_dir, "NeoCSCP/src/wasm/x1turbo/src")
        self.assertEqual(plan.frontend_excluded, {})

    def test_the_core_source_list_of_a_machine_comes_from_its_vcxproj(self):
        for machine in ("msx1", "mz700", "pc9801", "x1twin"):
            plan = build_machine_plan(ROOT, machine, MAC_NEO_SOURCES, MAC_MM_SOURCES)
            vcxproj = set(vcxproj_sources(ROOT, machine))
            for source in plan.core_sources:
                self.assertIn(source, vcxproj)
            self.assertNotIn("src/config.cpp", plan.core_sources)
            self.assertFalse([s for s in plan.core_sources if s.startswith("src/win32/")])
            # the machine selector of the vcxproj is the definition of the build
            definitions = [d for d in vcxproj_definitions(ROOT, machine)
                           if d not in ("WIN32", "_WINDOWS", "_DEBUG", "NDEBUG")]
            self.assertTrue(definitions)
            self.assertIn(f"-D{definitions[0]}=1", plan.defines)

    def test_project_selects_compat_and_its_header_for_core_and_bridge(self):
        plan = mac_machine_plan(ROOT, "x1turbo")
        self.assertIn("src/vm/mb8877_compat.cpp", plan.core_sources)
        self.assertIn("-D_MB8877_COMPAT=1", plan.defines)
        self.assertIn("-D_MB8877_COMPAT=1", plan.bridge_defines)
        self.assertIn("mb8877", plan.config.device_keys)
        self.assertNotIn("mb8877_compat", plan.config.device_keys)
        self.assertEqual(device_keys_of_sources(["src/vm/mb8877_compat.cpp"]), ["mb8877"])
        # A machine without MB8877 needs no compat macro or source.
        other = mac_machine_plan(ROOT, "colecovision")
        self.assertNotIn("-D_MB8877_COMPAT=1", other.defines)
        self.assertNotIn("src/vm/mb8877_compat.cpp", other.core_sources)

    def test_a_machine_without_generated_artifacts_has_no_plan(self):
        # TEM-0238: the silent fallback to the legacy config translation unit
        # is abolished.  A machine without generated artifacts fails at plan
        # time, with the reason that goes to the ledger.
        with self.assertRaises(PlanError) as caught:
            _generated_config(ROOT, "a_machine_without_generated_artifacts")
        message = str(caught.exception)
        self.assertIn("generated artifacts are missing", message)
        self.assertIn("machine_generation.py", message)

    def test_the_config_of_a_machine_is_the_generated_one(self):
        plan = build_machine_plan(ROOT, "msx1", MAC_NEO_SOURCES, MAC_MM_SOURCES)
        self.assertEqual(plan.config.mode, "generated")
        self.assertEqual(plan.config.source, "NeoCSCP/src/wasm/msx1/src/config.cpp")
        self.assertIn("-DNEO_MAC_GENERATED_CONFIG=1", plan.defines)

    def test_a_frontend_file_that_adapts_through_defines_is_kept(self):
        # TEM-0238: the device catalog is a machine independent file; it
        # adapts per machine through the device set of the generated config.
        # The text scan of TEM-0234 dropped it for every non X1 machine.
        for machine in ("msx1", "x1turbo", "mz700", "colecovision"):
            plan = build_machine_plan(ROOT, machine, MAC_NEO_SOURCES, MAC_MM_SOURCES)
            self.assertIn("NeoCSCP/platform/mac/mac_vm_device_catalog.cpp",
                          plan.frontend_sources)
            self.assertEqual(plan.frontend_excluded, {})


if __name__ == "__main__":
    unittest.main()
