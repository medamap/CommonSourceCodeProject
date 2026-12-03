"""Tests of the ticket verification integration of the smoke suite."""

from __future__ import annotations

import os
import unittest

from tools.smoke_runner.suite import (
    Refusal,
    aggregate_verdict,
    classify_reason,
    guard_output_destination,
)


class GuardTest(unittest.TestCase):
    def setUp(self) -> None:
        import tempfile

        self._temporary = tempfile.TemporaryDirectory()
        self.root = self._temporary.name

    def tearDown(self) -> None:
        self._temporary.cleanup()

    def test_a_fresh_stage_destination_is_accepted(self) -> None:
        guard_output_destination("worker", self.root, "run-1", ["boot"])

    def test_an_existing_run_id_is_refused(self) -> None:
        os.makedirs(os.path.join(self.root, "worker", "boot", "run-1"))
        with self.assertRaises(Refusal) as raised:
            guard_output_destination("worker", self.root, "run-1", ["boot"])
        self.assertEqual(raised.exception.code, "run_id_already_exists")

    def test_stage1_may_not_write_into_the_worker_evidence(self) -> None:
        os.makedirs(os.path.join(self.root, "worker", "boot", "run-1"))
        with self.assertRaises(Refusal) as raised:
            guard_output_destination("stage1", self.root, "run-2", ["boot"])
        self.assertEqual(raised.exception.code, "worker_evidence_directory_reuse")

    def test_audit_may_not_write_into_the_worker_evidence(self) -> None:
        os.makedirs(os.path.join(self.root, "worker"))
        with self.assertRaises(Refusal) as raised:
            guard_output_destination("audit", self.root, "run-2", ["boot"])
        self.assertEqual(raised.exception.code, "worker_evidence_directory_reuse")

    def test_the_worker_may_not_write_into_a_stage1_evidence(self) -> None:
        os.makedirs(os.path.join(self.root, "stage1", "boot"))
        with self.assertRaises(Refusal) as raised:
            guard_output_destination("worker", self.root, "run-2", ["boot"])
        self.assertEqual(raised.exception.code, "stage_output_not_private")


class VerdictTest(unittest.TestCase):
    def test_a_failed_observation_fails_the_stage(self) -> None:
        aggregate = aggregate_verdict(
            [
                {"observation": "boot", "verdict": "pass", "reason_codes": []},
                {"observation": "screen", "verdict": "fail", "reason_codes": ["region_compare"]},
            ]
        )
        self.assertEqual(aggregate["aggregate"], "fail")
        self.assertIn("screen_region_compare", aggregate["reason_codes"])

    def test_a_blocked_observation_blocks_the_stage(self) -> None:
        aggregate = aggregate_verdict(
            [
                {"observation": "boot", "verdict": "pass", "reason_codes": []},
                {"observation": "memory", "verdict": "blocked", "reason_codes": ["launch_path_unreachable"]},
            ]
        )
        self.assertEqual(aggregate["aggregate"], "blocked")
        self.assertIn("transport_launch_path_unreachable", aggregate["reason_codes"])

    def test_a_not_run_observation_blocks_the_stage(self) -> None:
        aggregate = aggregate_verdict(
            [{"observation": "input", "verdict": "not_run", "reason_codes": []}]
        )
        self.assertEqual(aggregate["aggregate"], "blocked")

    def test_all_passing_observations_pass_the_stage(self) -> None:
        aggregate = aggregate_verdict(
            [
                {"observation": "boot", "verdict": "pass", "reason_codes": []},
                {"observation": "input", "verdict": "pass", "reason_codes": []},
            ]
        )
        self.assertEqual(aggregate["aggregate"], "pass")
        self.assertEqual(aggregate["reason_codes"], [])

    def test_reason_codes_are_mapped_onto_the_families_of_the_design(self) -> None:
        self.assertTrue(classify_reason("boot", "reply_timeout").startswith("transport_"))
        self.assertTrue(classify_reason("boot", "invalid_reply_payload").startswith("protocol_"))
        self.assertTrue(classify_reason("memory", "artifact_sha256").startswith("artifact_"))
        self.assertTrue(classify_reason("screen", "region_compare").startswith("screen_"))
        self.assertEqual(classify_reason("boot", ""), "")


if __name__ == "__main__":
    unittest.main()
