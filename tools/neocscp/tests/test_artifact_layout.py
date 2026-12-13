"""TEM-0263: the artifact folder of a run carries the date only.

The tests guard the facts of the new layout:

  * the artifact folder is named ``{platform}_{yyyymmdd}`` -- no time in the
    name;
  * the work directory of a run keeps the time
    (``{platform}_{yyyymmdd-hhmmss}``), so the runs of one day stay
    separated;
  * a rebuild of the same day lands in the same folder: the bundle of the
    machine is replaced by the new build;
  * ``SHA256SUMS`` is regenerated from the current content of the artifact
    folder.
"""

import plistlib
import re
import tempfile
import unittest
import uuid
from datetime import datetime
from pathlib import Path
from unittest import mock

from tools.neocscp.allexecute import default_directories
from tools.neocscp.batch_build import (
    ARTIFACT_CHECKSUMS,
    install_bundle,
    write_artifact_checksums,
)
from tools.neocscp.mac_app_bundle import (
    _default_internal_version,
    package_mac_app,
)
from tools.neocscp.platforms import artifact_stamp, run_stamp

ROOT = Path(__file__).resolve().parents[3]
SCRATCH = ROOT / "scratch" / "test_artifact_layout"


def fresh_dir(name: str) -> Path:
    """A fresh directory of the test (nothing is ever deleted)."""
    path = SCRATCH / f"{name}-{uuid.uuid4().hex[:8]}"
    path.mkdir(parents=True, exist_ok=True)
    return path

MOMENT = datetime(2026, 12, 6, 5, 7, 33)


class StampTest(unittest.TestCase):
    def test_the_artifact_folder_carries_the_date_only(self):
        stamp = artifact_stamp("mac", MOMENT)
        self.assertEqual(stamp, "mac_20261206")
        self.assertNotIn("-", stamp)
        self.assertNotIn("050733", stamp)

    def test_the_platform_identifier_stays_lowercase(self):
        for platform in ("windows", "mac", "old-mac", "android", "ios", "linux",
                         "wasm", "rasppi-baremetal"):
            stamp = artifact_stamp(platform, MOMENT)
            self.assertEqual(stamp, platform + "_20261206")
            self.assertEqual(stamp, stamp.lower())

    def test_the_work_directory_keeps_the_time(self):
        self.assertEqual(run_stamp("mac", MOMENT), "mac_20261206-050733")

    def test_the_two_directories_of_a_run_differ(self):
        directories = default_directories("mac", SCRATCH)
        self.assertEqual(directories["artifact_dir"], SCRATCH / "mac_20261206")
        self.assertEqual(directories["works_dir"].parent, SCRATCH / "works")
        self.assertRegex(directories["works_dir"].name, r"^mac_\d{8}-\d{6}$")
        self.assertRegex(directories["artifact_dir"].name, r"^mac_\d{8}$")


class ReplacementTest(unittest.TestCase):
    def test_a_rebuild_of_the_same_day_replaces_the_bundle_of_the_machine(self):
        artifact_dir = fresh_dir("replace")
        target = artifact_dir / "x1turbo.app"

        first = fresh_dir("replace_build_first")
        (first / "marker.txt").write_text("first\n", encoding="utf-8")
        replaced = install_bundle(first, target)
        self.assertFalse(replaced)
        self.assertTrue(target.is_dir())
        self.assertEqual((target / "marker.txt").read_text(), "first\n")

        # The second build of the same day finds the bundle already there.
        second = fresh_dir("replace_build_second")
        (second / "marker.txt").write_text("second\n", encoding="utf-8")
        replaced = install_bundle(second, target)
        self.assertTrue(replaced)
        self.assertTrue(target.is_dir())
        self.assertEqual((target / "marker.txt").read_text(), "second\n")
        self.assertFalse(second.exists())

    def test_a_bundle_of_another_machine_is_not_touched(self):
        artifact_dir = fresh_dir("keep_other")
        other = artifact_dir / "mz700.app"
        other.mkdir(parents=True, exist_ok=True)
        (other / "marker.txt").write_text("other\n", encoding="utf-8")

        build = fresh_dir("keep_other_build")
        (build / "marker.txt").write_text("new\n", encoding="utf-8")
        install_bundle(build, artifact_dir / "x1turbo.app")

        self.assertTrue(other.is_dir())
        self.assertEqual((other / "marker.txt").read_text(), "other\n")


class ChecksumTest(unittest.TestCase):
    def test_the_checksum_list_is_written_from_the_content_of_the_folder(self):
        artifact_dir = fresh_dir("checksums")
        bundle = artifact_dir / "x1turbo.app"
        bundle.mkdir(parents=True, exist_ok=True)
        (bundle / "marker.txt").write_text("one\n", encoding="utf-8")

        first = write_artifact_checksums(artifact_dir)
        self.assertEqual(first["bundles"], ["x1turbo.app"])
        checksum_path = artifact_dir / ARTIFACT_CHECKSUMS
        self.assertTrue(checksum_path.is_file())
        first_text = checksum_path.read_text()
        self.assertIn("x1turbo.app", first_text)
        self.assertEqual(len(first_text.strip().splitlines()), 1)

        # A rebuild of the same day updates the list.
        (bundle / "marker.txt").write_text("two\n", encoding="utf-8")
        second = write_artifact_checksums(artifact_dir)
        second_text = checksum_path.read_text()
        self.assertNotEqual(first_text, second_text)

        # The list describes every bundle of the folder.
        other = artifact_dir / "mz700.app"
        other.mkdir(parents=True, exist_ok=True)
        (other / "marker.txt").write_text("other\n", encoding="utf-8")
        third = write_artifact_checksums(artifact_dir)
        self.assertEqual(third["bundles"], ["mz700.app", "x1turbo.app"])
        self.assertEqual(len(checksum_path.read_text().strip().splitlines()), 2)


class InternalVersionTest(unittest.TestCase):
    VERSION_RE = re.compile(r"^V[0-9]{8}_[0-9]{6}$")

    def test_default_internal_version_format(self):
        moment = datetime(2026, 12, 11, 4, 15, 30)
        self.assertEqual(_default_internal_version(moment), "V20261211_041530")

    def _package_with_stub_icns(self, tmp: Path, **kwargs):
        binary = tmp / "x1turbo-bare"
        binary.write_bytes(b"#!/bin/sh\n")
        icns = tmp / "stub.icns"
        icns.write_bytes(b"icns")
        out_dir = tmp / "out"
        out_dir.mkdir(parents=True, exist_ok=True)
        manifest = package_mac_app(
            machine="x1turbo",
            binary=binary,
            out_dir=out_dir,
            icns_file=icns,
            **kwargs,
        )
        plist_path = Path(manifest["bundle"]["info_plist_path"])
        with plist_path.open("rb") as fp:
            return plistlib.load(fp)

    def test_package_mac_app_defaults_to_single_build_timestamp(self):
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            before = datetime.now().replace(microsecond=0)
            info = self._package_with_stub_icns(tmp)
            after = datetime.now().replace(microsecond=0)

        short_ver = info["CFBundleShortVersionString"]
        build_ver = info["CFBundleVersion"]
        self.assertRegex(short_ver, self.VERSION_RE)
        self.assertEqual(short_ver, build_ver)
        parsed = datetime.strptime(short_ver, "V%Y%m%d_%H%M%S")
        self.assertGreaterEqual(parsed, before)
        self.assertLessEqual(parsed, after)

    def test_package_mac_app_respects_explicit_versions(self):
        with tempfile.TemporaryDirectory() as td:
            tmp = Path(td)
            info = self._package_with_stub_icns(
                tmp, version="2.3.4", build_version="99"
            )
        self.assertEqual(info["CFBundleShortVersionString"], "2.3.4")
        self.assertEqual(info["CFBundleVersion"], "99")

    def test_package_mac_app_partial_explicit_version(self):
        fixed = "V20261211_041530"
        with mock.patch(
            "tools.neocscp.mac_app_bundle._default_internal_version",
            return_value=fixed,
        ) as patched:
            with tempfile.TemporaryDirectory() as td:
                tmp = Path(td)
                info_only_short = self._package_with_stub_icns(tmp, version="9.9")
            with tempfile.TemporaryDirectory() as td:
                tmp = Path(td)
                info_only_build = self._package_with_stub_icns(
                    tmp, build_version="42"
                )
            self.assertEqual(patched.call_count, 2)

        self.assertEqual(info_only_short["CFBundleShortVersionString"], "9.9")
        self.assertEqual(info_only_short["CFBundleVersion"], fixed)
        self.assertEqual(info_only_build["CFBundleShortVersionString"], fixed)
        self.assertEqual(info_only_build["CFBundleVersion"], "42")


if __name__ == "__main__":
    unittest.main()
