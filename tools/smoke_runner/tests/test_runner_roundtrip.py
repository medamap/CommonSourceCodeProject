"""Round-trip verification of the runner against the dummy control-plane peer."""

from __future__ import annotations

import hashlib
import json
import os
import sys
import unittest

from tools.smoke_runner.evidence import verify_manifest
from tools.smoke_runner.runner import run_scenario
from tools.smoke_runner.scenario import load_profile, load_scenario
from tools.smoke_runner.tests.dummy_peer import (
    MEMORY_PATTERN,
    MEMORY_SHA256,
    READY_RECT,
    STATE_RECT,
    emit_references,
    render_screen,
)
from tools.smoke_runner.tests.support import REPO_ROOT, make_temp_dir, remove_temp_dir

IDLE_SHA256 = hashlib.sha256(render_screen(False)).hexdigest()
ACK_SHA256 = hashlib.sha256(render_screen(True)).hexdigest()

PROFILE = {
    "schema_version": 1,
    "profile_id": "dummy-x1turbo",
    "profile_version": "1",
    "machine": "x1turbo",
    "launch": {
        "command": sys.executable,
        "args": [
            "-m",
            "tools.smoke_runner.tests.dummy_peer",
            "--inbox",
            "{inbox}",
            "--outbox",
            "{outbox}",
            "--artifact-dir",
            "{artifact_dir}",
        ],
        "cwd": REPO_ROOT,
    },
}

SCENARIO = {
    "schema_version": 1,
    "scenario_id": "smoke-x1turbo-dummy",
    "machine": "x1turbo",
    "observations": ["boot", "memory", "input", "screen"],
    "arms": [{"name": "control"}, {"name": "keyed"}],
    "steps": [
        {
            "id": "ping",
            "observation": "boot",
            "operation": "ping",
            "command": "cp.ping",
            "payload": "",
            "timeout_s": 30,
            "expect": {
                "outer_status": "ok",
                "inner_status": "ok",
                "generation": "nonzero",
                "fields": {"pong": True, "transport": "file_spool"},
            },
        },
        {
            "id": "capabilities",
            "observation": "boot",
            "operation": "capabilities",
            "command": "cp.capabilities",
            "payload": "",
            "expect": {
                "outer_status": "ok",
                "inner_status": "ok",
                "fields": {"transport": "file_spool"},
                "field_presence": ["commands"],
            },
        },
        {
            "id": "reset",
            "observation": "boot",
            "operation": "reset",
            "command": "control.reset",
            "payload": "kind=hard",
            "expect": {
                "outer_status": "ok",
                "inner_status": "ok",
                "fields": {"reset_kind": "hard", "reset_count": 1},
            },
        },
        {
            "id": "ping-after-reset",
            "observation": "boot",
            "operation": "ping",
            "command": "cp.ping",
            "payload": "",
            "expect": {"outer_status": "ok", "inner_status": "ok", "generation": "nonzero"},
        },
        {
            "id": "memory",
            "observation": "memory",
            "operation": "memory",
            "command": "observe.memory",
            "payload": "device=z80_0 target=memory.bus kind=region offset=32768 length=64 "
            "write_artifact=true inline=false artifact={stem}",
            "expect": {
                "outer_status": "ok",
                "inner_status": "ok",
                "inner_generation_matches": True,
                "fields": {
                    "source": "semantic_declaration",
                    "semantic_declared": True,
                    "fallback_used": False,
                    "resolved_target": "z80_0.memory.bus",
                    "offset_bytes": 32768,
                    "logical_length_bytes": 64,
                    "byte_count": 64,
                    "sha256": MEMORY_SHA256,
                },
                "artifact": {
                    "kind": "bin",
                    "sha256": MEMORY_SHA256,
                    "byte_count": 64,
                    "hex": MEMORY_PATTERN.hex(),
                    "sidecar_fields": {"offset": 32768, "length": 64},
                },
            },
            "artifact": {"kind": "bin"},
        },
        {
            "id": "screen-boot",
            "observation": "screen",
            "operation": "shot",
            "command": "observe.screenshot",
            "payload": "scale=0.25 write_artifact=true inline=false artifact={stem}",
            "expect": {
                "outer_status": "ok",
                "inner_status": "ok",
                "fields": {
                    "scale": "0.25",
                    "format": "png",
                    "width": 160,
                    "height": 100,
                    "source_width": 640,
                    "source_height": 400,
                },
                "artifact": {"kind": "png", "sha256": IDLE_SHA256},
                "region": {"reference": "reference/ready-idle.png", "rect": list(READY_RECT), "tolerance": 0},
            },
            "artifact": {"kind": "png"},
        },
        {
            "id": "tap",
            "observation": "input",
            "operation": "tap",
            "command": "control.key",
            "payload": "action=tap key=VK_A hold_frames=2",
            "arms": ["keyed"],
            "expect": {
                "outer_status": "ok",
                "inner_status": "ok",
                "fields": {"action": "tap", "legacy_vk": 65, "hold_frames": 2, "key_pressed": True},
            },
        },
        {
            "id": "screen-ack",
            "observation": "screen",
            "operation": "shot",
            "command": "observe.screenshot",
            "payload": "scale=0.25 write_artifact=true inline=false artifact={stem}",
            "arms": ["keyed"],
            "expect": {
                "outer_status": "ok",
                "inner_status": "ok",
                "fields": {"scale": "0.25", "format": "png"},
                "artifact": {"kind": "png", "sha256": ACK_SHA256},
                "region": {"reference": "reference/ready-ack.png", "rect": list(STATE_RECT), "tolerance": 0},
            },
            "artifact": {"kind": "png"},
        },
        {
            "id": "screen-idle",
            "observation": "screen",
            "operation": "shot",
            "command": "observe.screenshot",
            "payload": "scale=0.25 write_artifact=true inline=false artifact={stem}",
            "arms": ["control"],
            "expect": {
                "outer_status": "ok",
                "inner_status": "ok",
                "fields": {"scale": "0.25", "format": "png"},
                "artifact": {"kind": "png", "sha256": IDLE_SHA256},
                "region": {"reference": "reference/ready-idle.png", "rect": list(STATE_RECT), "tolerance": 0},
            },
            "artifact": {"kind": "png"},
        },
    ],
}


class RoundTripTest(unittest.TestCase):
    def setUp(self):
        self.tmp = make_temp_dir("roundtrip-")
        self.reference_dir = os.path.join(self.tmp, "reference")
        emit_references(self.reference_dir)
        self.profile_path = os.path.join(self.tmp, "profile.json")
        with open(self.profile_path, "w", encoding="utf-8", newline="") as handle:
            handle.write(json.dumps(PROFILE, ensure_ascii=False, indent=2) + "\n")
        self.scenario_path = os.path.join(self.tmp, "scenario.json")
        with open(self.scenario_path, "w", encoding="utf-8", newline="") as handle:
            handle.write(json.dumps(SCENARIO, ensure_ascii=False, indent=2) + "\n")

    def tearDown(self):
        remove_temp_dir(self.tmp)

    def test_round_trip_collects_evidence_and_aggregates(self):
        profile = load_profile(self.profile_path)
        scenario = load_scenario(self.scenario_path)
        out_dir = os.path.join(self.tmp, "evidence")
        os.makedirs(out_dir, exist_ok=True)
        outcome = run_scenario(
            profile,
            scenario,
            out_dir,
            scenario_dir=self.tmp,
            workspace=REPO_ROOT,
            profile_path=self.profile_path,
        )
        self.assertEqual(outcome["verdict"], "pass", json.dumps(outcome["result"], ensure_ascii=False)[:4000])

        run_dir = outcome["run_dir"]
        for arm in ("control", "keyed"):
            self.assertTrue(os.path.isfile(os.path.join(run_dir, arm, "inbox.jsonl")))
            self.assertTrue(os.path.isfile(os.path.join(run_dir, arm, "outbox.jsonl")))
            self.assertTrue(os.path.isdir(os.path.join(run_dir, arm, "artifacts")))
        for name in ("events.jsonl", "result.json", "manifest.json", "manifest.sha256", "profile.json"):
            self.assertTrue(os.path.isfile(os.path.join(run_dir, name)), name)
        self.assertTrue(os.path.isdir(os.path.join(run_dir, "reference")))

        artifacts = os.listdir(os.path.join(run_dir, "keyed", "artifacts"))
        self.assertTrue(any(name.endswith(".bin") for name in artifacts))
        self.assertTrue(any(name.endswith(".png") for name in artifacts))
        self.assertTrue(any(name.endswith(".json") for name in artifacts))

        with open(os.path.join(run_dir, "events.jsonl"), "r", encoding="utf-8") as handle:
            events = [json.loads(line) for line in handle if line.strip()]
        kinds = {event["kind"] for event in events}
        self.assertIn("request_sent", kinds)
        self.assertIn("reply_received", kinds)
        self.assertIn("judged", kinds)

        with open(os.path.join(run_dir, "result.json"), "r", encoding="utf-8") as handle:
            result = json.load(handle)
        self.assertEqual(result["verdict"], "pass")
        for observation in ("boot", "memory", "input", "screen"):
            self.assertEqual(result["observations"][observation]["verdict"], "pass", observation)

        manifest = verify_manifest(run_dir)
        self.assertTrue(manifest["ok"], json.dumps(manifest))
        self.assertEqual(manifest["manifest_sha256"], outcome["manifest_sha256"])

        with open(os.path.join(run_dir, "result.json"), "r", encoding="utf-8") as handle:
            result = json.load(handle)
        self.assertTrue(result["evidence_consistency"])
        for entry in result["evidence_consistency"]:
            self.assertTrue(entry["matches"], json.dumps(entry))
        self.assertEqual(result["missing_evidence"], [])

    def test_artifact_stem_outside_the_artifact_directory_is_rejected(self):
        scenario = json.loads(json.dumps(SCENARIO))
        for step in scenario["steps"]:
            if step["id"] == "memory":
                step["artifact"] = {"kind": "bin", "stem": "../escaped"}
        path = os.path.join(self.tmp, "scenario-escape.json")
        with open(path, "w", encoding="utf-8", newline="") as handle:
            handle.write(json.dumps(scenario, ensure_ascii=False, indent=2) + "\n")
        out_dir = os.path.join(self.tmp, "evidence-escape")
        os.makedirs(out_dir, exist_ok=True)
        outcome = run_scenario(
            load_profile(self.profile_path),
            load_scenario(path),
            out_dir,
            scenario_dir=self.tmp,
            workspace=REPO_ROOT,
            profile_path=self.profile_path,
        )
        self.assertEqual(outcome["verdict"], "fail")
        with open(os.path.join(outcome["run_dir"], "result.json"), "r", encoding="utf-8") as handle:
            result = json.load(handle)
        self.assertIn("artifact_path_rejected", result["reason_codes"])

    def test_missing_peer_is_blocked_and_not_silently_passed(self):
        profile = dict(PROFILE)
        profile["launch"] = dict(PROFILE["launch"])
        profile["launch"]["args"] = [
            "-c",
            "import time; time.sleep(30)",
        ]
        profile_path = os.path.join(self.tmp, "profile-dead.json")
        with open(profile_path, "w", encoding="utf-8", newline="") as handle:
            handle.write(json.dumps(profile, ensure_ascii=False, indent=2) + "\n")
        scenario = load_scenario(self.scenario_path)
        short_scenario = json.loads(json.dumps(SCENARIO))
        for step in short_scenario["steps"]:
            step["timeout_s"] = 3
        short_path = os.path.join(self.tmp, "scenario-short.json")
        with open(short_path, "w", encoding="utf-8", newline="") as handle:
            handle.write(json.dumps(short_scenario, ensure_ascii=False, indent=2) + "\n")
        scenario = load_scenario(short_path)
        out_dir = os.path.join(self.tmp, "evidence-dead")
        os.makedirs(out_dir, exist_ok=True)
        outcome = run_scenario(
            load_profile(profile_path),
            scenario,
            out_dir,
            scenario_dir=self.tmp,
            workspace=REPO_ROOT,
            profile_path=profile_path,
        )
        self.assertEqual(outcome["verdict"], "blocked")
        with open(os.path.join(outcome["run_dir"], "result.json"), "r", encoding="utf-8") as handle:
            result = json.load(handle)
        self.assertIn("launch_path_unreachable", result["reason_codes"])


if __name__ == "__main__":
    unittest.main()
