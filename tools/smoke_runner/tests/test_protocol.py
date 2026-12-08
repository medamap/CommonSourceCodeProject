"""Tests of the public control-plane client."""

from __future__ import annotations

import json
import os
import unittest

from tools.smoke_runner.protocol import (
    ProtocolError,
    SpoolClient,
    build_request,
    dumps_line,
    loads_line,
    parse_inner_payload,
)
from tools.smoke_runner.tests.support import make_temp_dir, remove_temp_dir


class EnvelopeTest(unittest.TestCase):
    def test_request_envelope_shape(self):
        request = build_request("arm-boot-ping-001", "cp.ping", "", generation=3)
        self.assertEqual(request["is_reply"], False)
        self.assertEqual(request["command"], "cp.ping")
        self.assertEqual(request["generation"], 3)
        self.assertEqual(request["sequence"], 0)
        line = dumps_line(request)
        self.assertNotIn("\n", line)
        self.assertEqual(loads_line(line), request)

    def test_invalid_line_is_rejected(self):
        with self.assertRaises(ProtocolError):
            loads_line("{not json")

    def test_inner_payload_is_read_in_second_stage(self):
        reply = {"payload": "{\"status\":\"ok\"}"}
        self.assertEqual(parse_inner_payload(reply)["status"], "ok")
        with self.assertRaises(ProtocolError):
            parse_inner_payload({"payload": "not json"})


class SpoolClientTest(unittest.TestCase):
    def setUp(self):
        self.tmp = make_temp_dir("protocol-")
        self.inbox = os.path.join(self.tmp, "inbox.jsonl")
        self.outbox = os.path.join(self.tmp, "outbox.jsonl")
        for path in (self.inbox, self.outbox):
            with open(path, "w", encoding="utf-8", newline=""):
                pass
        self.client = SpoolClient(self.inbox, self.outbox)

    def tearDown(self):
        remove_temp_dir(self.tmp)

    def _append_reply(self, reply):
        with open(self.outbox, "a", encoding="utf-8", newline="") as handle:
            handle.write(json.dumps(reply) + "\n")

    def test_request_is_appended_as_one_complete_line(self):
        self.client.send(build_request("r1", "cp.ping", ""))
        with open(self.inbox, "r", encoding="utf-8") as handle:
            content = handle.read()
        self.assertTrue(content.endswith("\n"))
        self.assertEqual(len(content.strip().split("\n")), 1)

    def test_reply_is_correlated_by_request_id_and_command(self):
        self._append_reply(
            {
                "request_id": "r1",
                "command": "cp.ping",
                "sequence": 1,
                "frame_index": 3,
                "generation": 1,
                "is_reply": True,
                "status": "ok",
                "status_detail": "",
                "payload": "{\"pong\":true}",
            }
        )
        reply = self.client.wait_for_reply("r1", "cp.ping", timeout_s=1.0)
        self.assertIsNotNone(reply)
        self.assertEqual(reply["frame_index"], 3)
        self.assertEqual(self.client.audit.violations, [])

    def test_partial_line_is_kept_until_line_feed_arrives(self):
        payload = json.dumps(
            {
                "request_id": "r1",
                "command": "cp.ping",
                "sequence": 1,
                "frame_index": 1,
                "generation": 1,
                "is_reply": True,
                "status": "ok",
                "status_detail": "",
                "payload": "{}",
            }
        )
        with open(self.outbox, "a", encoding="utf-8", newline="") as handle:
            handle.write(payload[:20])
            handle.flush()
        self.assertEqual(self.client.poll(), [])
        with open(self.outbox, "a", encoding="utf-8", newline="") as handle:
            handle.write(payload[20:] + "\n")
            handle.flush()
        replies = self.client.poll()
        self.assertEqual(len(replies), 1)
        with open(self.outbox, "r", encoding="utf-8") as handle:
            self.assertEqual(len(handle.read().strip().split("\n")), 1)

    def test_non_increasing_sequence_is_reported(self):
        self._append_reply(
            {
                "request_id": "r1",
                "command": "cp.ping",
                "sequence": 5,
                "frame_index": 1,
                "generation": 1,
                "is_reply": True,
                "status": "ok",
                "status_detail": "",
                "payload": "{}",
            }
        )
        self.client.wait_for_reply("r1", "cp.ping", timeout_s=1.0)
        self._append_reply(
            {
                "request_id": "r2",
                "command": "cp.ping",
                "sequence": 5,
                "frame_index": 2,
                "generation": 1,
                "is_reply": True,
                "status": "ok",
                "status_detail": "",
                "payload": "{}",
            }
        )
        self.client.wait_for_reply("r2", "cp.ping", timeout_s=1.0)
        self.assertTrue(any("increasing" in item for item in self.client.audit.violations))

    def test_timeout_does_not_resend(self):
        request = build_request("r1", "cp.ping", "")
        self.client.send(request)
        reply = self.client.wait_for_reply("r1", "cp.ping", timeout_s=0.1)
        self.assertIsNone(reply)
        with open(self.inbox, "r", encoding="utf-8") as handle:
            self.assertEqual(len(handle.read().strip().split("\n")), 1)


if __name__ == "__main__":
    unittest.main()
