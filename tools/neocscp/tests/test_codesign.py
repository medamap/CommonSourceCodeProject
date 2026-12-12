"""TEM-0354: retain complete signing diagnostics through the build caller."""

import contextlib
import io
import json
import plistlib
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.neocscp import mac_app_bundle as signing
from tools.neocscp.batch_build import Ledger, build_one_machine, format_ledger_line


class CodesignDiagnosticsTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.app = self.base / "probe.app"
        self.macos = self.app / "Contents" / "MacOS"
        self.macos.mkdir(parents=True)
        (self.app / "Contents" / "Info.plist").write_bytes(
            plistlib.dumps({"CFBundleExecutable": "probe"}))
        # Long, multiline diagnostics with whitespace and CRLF defeat both
        # the old marker filter and the old 12-line / 4000-character limits.
        self.raw = b"  first\r\n\n" + b"error: " + b"x" * 5000 + b"\n" * 20 + b"  last  \r\n"
        self.failed = subprocess.CompletedProcess([], 1, b"stdout\n", self.raw)
        self.ok = subprocess.CompletedProcess([], 0, b"", b"")
        self.detail = subprocess.CompletedProcess([], 0, "", "signature detail\n")
        self.display = io.StringIO()

    def test_nested_bundle_and_verify_failures_keep_raw_bytes(self):
        for stage in ("nested", "bundle", "verify"):
            with self.subTest(stage=stage):
                nested = self.macos / "nested"
                if stage == "nested":
                    nested.write_bytes(b"\xcf\xfa\xed\xfe")
                elif nested.exists():
                    nested.unlink()
                responses = [self.ok, self.failed] if stage == "verify" else [self.failed]
                log = self.base / f"{stage}.log"
                with patch.object(signing.subprocess, "run", side_effect=responses), \
                        contextlib.redirect_stderr(self.display), \
                        self.assertRaises(signing.CodesignError) as caught:
                    signing.codesign_app_bundle(self.app, log_path=log)
                self.assertEqual(log.read_bytes(), self.raw)
                self.assertEqual(caught.exception.stderr, self.raw)
                self.assertIn(self.raw.decode(), str(caught.exception))
                self.assertIn(self.raw.decode(), self.display.getvalue())

    def test_batch_ledger_and_failure_display_keep_full_diagnostics(self):
        def fail_build(*args, **kwargs):
            return signing.codesign_app_bundle(self.app)

        with patch("tools.neocscp.batch_build.build_machine_app", side_effect=fail_build), \
                patch.object(signing.subprocess, "run", return_value=self.failed), \
                contextlib.redirect_stderr(self.display):
            record = build_one_machine("probe", self.base / "artifacts", self.base / "works", "mac")
        raw = self.raw.decode()
        self.assertEqual(record["status"], "failure")
        self.assertIn(raw, record["reason"])
        self.assertIn(raw, format_ledger_line(record))
        ledger = Ledger(self.base)
        ledger.append(record)
        self.assertIn(raw, json.loads(ledger.jsonl_path.read_text())["reason"])
        self.assertIn(self.raw, ledger.text_path.read_bytes())

    def test_fallback_keeps_original_failure_and_still_signs_adhoc(self):
        with patch("tools.neocscp.signing_identity.unlock_signing_keychain",
                   return_value={"attempted": False}), \
                patch.object(signing.subprocess, "run",
                             side_effect=[self.failed, self.ok, self.ok, self.detail]), \
                contextlib.redirect_stderr(self.display):
            record = signing.codesign_app_bundle(self.app, identity="missing", fallback_to_adhoc=True)
        self.assertEqual(record["identity"], "-")
        self.assertTrue(record["verified"])
        self.assertIn(self.raw.decode(), record["identity_fallback"]["note"])
        self.assertEqual((self.base / "logs/codesign.log").read_bytes(), self.raw)

    def test_success_keeps_result_commands_and_silence(self):
        with patch.object(signing.subprocess, "run", side_effect=[self.ok, self.ok, self.detail]) as run, \
                contextlib.redirect_stderr(self.display):
            record = signing.codesign_app_bundle(self.app, entitlements=self.base / "entitlements.plist")
        self.assertEqual(record, {"bundle": self.app.as_posix(), "identity": "-",
                                 "nested_signed": [], "verified": True, "detail": "signature detail"})
        self.assertEqual(run.call_args_list[0].args[0],
                         ["codesign", "--force", "--sign", "-", "--entitlements",
                          str(self.base / "entitlements.plist"), "--timestamp=none", str(self.app)])
        self.assertEqual(run.call_args_list[1].args[0],
                         ["codesign", "--verify", "--deep", "--strict", str(self.app)])
        self.assertEqual(self.display.getvalue(), "")
        self.assertFalse((self.base / "logs/codesign.log").exists())


if __name__ == "__main__":
    unittest.main()
