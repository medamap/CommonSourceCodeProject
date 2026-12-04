"""TEM-0244: the single entry point of the build pipeline.

The tests guard the facts the pipeline rests on:

  * the default run of the entry point covers the whole target set of the
    checkout (no machine is named in the tools);
  * the publication of the generated artifacts is idempotent, so a repeated
    run of the pipeline does not churn the working tree;
  * the frontend precheck compiles the frontend of a machine in the
    environment of that machine (its definitions, its device set).
"""

import argparse
import json
import unittest
from pathlib import Path

from tools.neocscp.allexecute import publish_artifacts, select_machines
from tools.neocscp.frontend_precheck import precheck_flags
from tools.neocscp.machine_generation import target_set
from tools.neocscp.machine_plan import build_machine_plan
from tools.neocscp.mac_app_bundle import MAC_MM_SOURCES, MAC_NEO_SOURCES

ROOT = Path(__file__).resolve().parents[3]


def _args(**kwargs) -> argparse.Namespace:
    defaults = {
        "machine": [],
        "all": False,
        "all_targets": False,
    }
    defaults.update(kwargs)
    return argparse.Namespace(**defaults)


class SelectionTest(unittest.TestCase):
    def test_the_default_run_covers_the_whole_target_set(self):
        machines = select_machines(_args(), ROOT)
        self.assertEqual(machines, target_set(ROOT))
        self.assertEqual(len(machines), 132)

    def test_an_explicit_selection_is_kept_in_order_without_duplicates(self):
        machines = select_machines(_args(machine=["msx1", "x1turbo", "msx1"]), ROOT)
        self.assertEqual(machines, ["msx1", "x1turbo"])


class PublicationTest(unittest.TestCase):
    def test_the_publication_is_idempotent(self):
        base = ROOT / "scratch" / "test_allexecute_publication"
        generated = base / "generated"
        canonical = base / "canonical"
        machine = "unittest"
        (generated / machine / "src").mkdir(parents=True, exist_ok=True)
        (generated / machine / "src" / "config.h").write_text("#pragma once\n", encoding="utf-8")
        (generated / machine / "machine-generation-manifest.json").write_text(
            json.dumps({"machine": machine, "generated_at": "2026-01-01T00:00:00"}) + "\n",
            encoding="utf-8")

        first = publish_artifacts(machine, generated / machine, canonical)
        self.assertEqual(first["src/config.h"], "written")

        # The second run sees the same content: nothing is written again.
        (generated / machine / "machine-generation-manifest.json").write_text(
            json.dumps({"machine": machine, "generated_at": "2026-06-06T06:06:06"}) + "\n",
            encoding="utf-8")
        second = publish_artifacts(machine, generated / machine, canonical)
        self.assertEqual(second["src/config.h"], "unchanged")
        # A manifest that differs only in the timestamp of the run is kept.
        self.assertEqual(second["machine-generation-manifest.json"], "unchanged")
        kept = json.loads((canonical / machine / "machine-generation-manifest.json")
                          .read_text(encoding="utf-8"))
        self.assertEqual(kept["generated_at"], "2026-01-01T00:00:00")

        # A changed derivation is published.
        (generated / machine / "src" / "config.h").write_text("#pragma once\n// changed\n",
                                                              encoding="utf-8")
        third = publish_artifacts(machine, generated / machine, canonical)
        self.assertEqual(third["src/config.h"], "written")
        self.assertIn("changed", (canonical / machine / "src" / "config.h").read_text())


class PrecheckFlagTest(unittest.TestCase):
    def test_the_precheck_compiles_the_frontend_in_the_environment_of_the_machine(self):
        plan = build_machine_plan(ROOT, "x1turbo", MAC_NEO_SOURCES, MAC_MM_SOURCES)
        flags = precheck_flags(plan)
        self.assertIn("-DNEO_MAC_GENERATED_CONFIG=1", flags)
        self.assertTrue(any(flag.startswith("-D") and "X1" in flag for flag in flags))
        self.assertIn("-Isrc", flags)


if __name__ == "__main__":
    unittest.main()
