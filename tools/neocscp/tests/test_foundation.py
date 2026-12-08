"""All approval data and generated Git histories here are fixture-only.

Tests use disposable repositories. They never create a commit in the workspace,
install approval policy, or touch source authorities in the actual checkout.
"""

import copy
import contextlib
import io
import json
import os
import subprocess
import tempfile
import unittest
from unittest import mock
from pathlib import Path

from tools.neocscp.canonical import Refusal, b64, canonical, sha, strict_load, unb64
from tools.neocscp.pipeline import atomic_review_bundle, build, current_inputs, documents, load_bundle, production_gate
from tools.neocscp.generate import main as cli
from tools.neocscp.sampling import resize_rgba
from tools.neocscp.source import Snapshot, resolve
from tools.neocscp.syntax import Inventory
from tools.neocscp.validate import validate


XML = b'''<?xml version="1.0" encoding="utf-8"?>
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
 <ItemGroup Condition="'$(Configuration)'=='Debug'">
  <ProjectConfiguration Include="Debug|x64"><Configuration>Debug</Configuration><Platform>x64</Platform></ProjectConfiguration>
  <ClCompile Include="..\\src\\config.cpp" />
  <ClCompile Include="..\\src\\config.cpp" />
  <ClInclude Include="..\\src\\config.h" />
  <ClInclude Include="..\\src\\missing.h" />
 </ItemGroup>
 <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.props" />
</Project>'''
PP = b'''/* #ifdef _TRAP
#include "fake.h"
#endif */
#ifndef VM_GUARD
#define VM_GUARD
#ifdef _REAL
// #include "old.h"
#include "actual/actual.h"
#elif defined(_OTHER)
#include "missing/missing.h"
#else
#define EMPTY
#endif
#endif
'''
CONFIG_H = b'''#ifndef CONFIG_GUARD
#define CONFIG_GUARD
typedef struct {
#ifdef HAS_TENKEY
 int keypad_mode;
#else
 int keypad_mode;
#endif
 bool enabled;
} config_t;
#endif
'''
CONFIG_CPP = b'''#include "config.h"
#if defined(HAS_TENKEY)
 config.keypad_mode = 17;
#else
 config.keypad_mode = UNKNOWN_DEFAULT;
#endif
const char *trap = "config.fake";
// config.fake2 = 9;
 config.enabled = GetPrivateProfileInt("Control", "Enabled", 1, path);
WritePrivateProfileString("Control", "Enabled", config.enabled, path);
'''
RESOURCE = b'''#ifdef __ANDROID__
#define ID_FILTER_NONE 41401
#define ID_FILTER_RGB 41403
#else
#define ID_FILTER_NONE 41403
#define ID_FILTER_RGB 41401
#endif
#define SAME 9
#define SAME 9
'''
CMAKE = b'''#[=[ include(fake.txt) ]=]
if(_REAL)
 include(_REAL.txt)
 set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -D_REAL -DHAS_TENKEY")
elseif(_OTHER)
 include(missing.txt)
else()
 set(OPAQUE [=[hello # not comment]=])
endif()
'''
FRAGMENT = b'''set(HEADER
 ../../../../../src/config.h
 ../../../../../src/res/resource.h
)
add_library(native-activity SHARED ${HEADER}
 ../../../../../src/config.cpp
 ../../../../../src/missing.cpp
)
'''
GRADLE = b'''// productFlavors { fake { } }
android {
 productFlavors {
  real { externalNativeBuild { cmake { arguments "-D_REAL=1" } } }
 }
 def text = "fake { bracket } // #"
}
'''


class Fixture:
    def __init__(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="tem0049-fixture-only-")
        self.root = Path(self.tmp.name)
        self.call("init", "-q")
        self.write("vc++2017/real.vcxproj", XML)
        self.write("src/vm/vm.h", PP)
        self.write("src/vm/actual/actual.h", b'#define DEVICE_NAME "Fixture"\n#define CONFIG_NAME "fixture"\n')
        self.write("src/config.h", CONFIG_H)
        self.write("src/config.cpp", CONFIG_CPP)
        self.write("src/res/resource.h", RESOURCE)
        self.write("src/res/real.rc", b'#pragma code_page(932)\nIDI ICON "real.ico"\nMENUITEM "\x82\xa0", SOME\n')
        self.write("src/res/real.ico", b"synthetic-fixture-only-not-an-icon")
        self.write("androidstudio/app/build.gradle", GRADLE)
        self.write("androidstudio/app/src/main/cpp/CMakeLists.txt", CMAKE)
        self.write("androidstudio/app/src/main/cpp/_REAL.txt", FRAGMENT)
        self.write("assets/a", b"fixture-a")
        os.symlink("../outside", self.root / "assets/link")
        self.call("add", "--all")
        self.seal()

    def seal(self):
        tree = self.call("write-tree").strip()
        env = {**os.environ, "GIT_AUTHOR_NAME": "fixture-only", "GIT_AUTHOR_EMAIL": "fixture@invalid", "GIT_COMMITTER_NAME": "fixture-only", "GIT_COMMITTER_EMAIL": "fixture@invalid", "GIT_AUTHOR_DATE": "2000-01-01T00:00:00Z", "GIT_COMMITTER_DATE": "2000-01-01T00:00:00Z"}
        commit = subprocess.run(["git", "-C", str(self.root), "commit-tree", tree.decode()], input=b"fixture-only\n", env=env, stdout=subprocess.PIPE, check=True).stdout.strip().decode()
        self.call("update-ref", "HEAD", commit)

    def call(self, *args):
        return subprocess.run(["git", "-C", str(self.root), *args], check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout

    def write(self, path, value):
        p = self.root / path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(value)

    def close(self):
        self.tmp.cleanup()


class CanonicalTests(unittest.TestCase):
    def test_exact_wire_bytes(self):
        self.assertEqual(canonical({"z": "\n\t\x7fあ😀", "a": 2}), b'{"a":2,"z":"\\u000a\\u0009\\u007f\\u3042\\ud83d\\ude00"}\n')

    def test_duplicate_and_non_json_values_rejected(self):
        for data in (b'{"a":1,"a":2}', b'{"x":NaN}', b'{"x":1.5}', b'{"x":9007199254740992}', b'{"x":"\\ud800"}'):
            with self.subTest(data=data), self.assertRaises(Refusal):
                strict_load(data)

    def test_base64_strictness(self):
        for value in ("AA", "AA==\n", "AB=="):
            with self.assertRaises(Refusal):
                unb64(value)


class FoundationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fixture = Fixture()
        cls.bundle = build(cls.fixture.root)

    @classmethod
    def tearDownClass(cls):
        cls.fixture.close()

    def reject_mutation(self, mutate, expected=None):
        bundle = copy.deepcopy(self.bundle)
        mutate(bundle)
        with self.assertRaises(Refusal) as cm:
            validate(self.fixture.root, bundle)
        if expected:
            self.assertEqual(cm.exception.code, expected)

    def test_raw_path_blob_span_and_cp932_opaque(self):
        b = self.bundle
        rc = next(e for e in b["manifest"]["entries"] if unb64(e["path_bytes_base64"]) == b"src/res/real.rc")
        self.assertEqual(rc["encoding_status"], "opaque-bytes-ascii-syntax-only")
        self.assertTrue(any(b"\x82\xa0" in unb64(r["evidence"]["raw_bytes_base64"]) for r in b["records"]))
        checks = validate(self.fixture.root, b)
        self.assertEqual((checks["xml_files"], checks["cmake_files"], checks["gradle_files"]), (1, 2, 1))

    def test_non_utf8_and_case_colliding_git_paths_without_fs_decode(self):
        fixture = Fixture()
        try:
            oid = fixture.call("rev-parse", "HEAD:assets/a").strip()
            # Git-only index entries: macOS refuses non-UTF-8 filesystem paths.
            # The snapshot reader must still preserve such paths from a tree.
            subprocess.run(["git", "-C", str(fixture.root), "update-index", "--index-info"],
                           input=b"100644 " + oid + b"\topaque-\xff\n100644 " + oid + b"\tassets/A\n", check=True)
            fixture.seal()
            bundle = build(fixture.root)
            self.assertTrue(any(e["display_path"] is None for e in bundle["manifest"]["entries"]))
            self.assertIn("CASE_COLLISION", {d["code"] for d in bundle["diagnostics"]})
        finally:
            fixture.close()

    def test_exact_multiset_rejects_same_count_replacement(self):
        def mutate(b):
            a = next(r for r in b["records"] if r["kind"] == "xml-reference-Include")
            a["value_bytes_base64"] = b64(b"..\\src\\invented.cpp")
        self.reject_mutation(mutate)

    def test_deleted_duplicated_and_unknown_records_rejected(self):
        self.reject_mutation(lambda b: b["records"].pop(0))
        self.reject_mutation(lambda b: b["records"].append(copy.deepcopy(b["records"][0])), "DUPLICATE_ID")
        self.reject_mutation(lambda b: b["records"][0].update(extra_unknown=1), "SCHEMA_MISMATCH")

    def test_missing_and_duplicate_diagnostics_preserved(self):
        codes = {d["code"] for d in self.bundle["diagnostics"]}
        self.assertTrue({"MISSING_LOCAL", "EXTERNAL_UNRESOLVED", "DEFINITION_CONFLICT", "DUPLICATE_DEFINITION"} <= codes)
        self.reject_mutation(lambda b: b.update(diagnostics=[]), "DIAGNOSTIC_MISSING")

    def test_condition_branch_and_owner_tampering_rejected(self):
        def mutate(b):
            r = next(r for r in b["records"] if r["kind"] == "condition" and r["name"] == "else")
            r["branch_prior_ids"] = []
        self.reject_mutation(mutate, "CONDITION_MISMATCH")
        self.reject_mutation(lambda b: b["records"][0].update(semantic_owner="android"), "SCHEMA_MISMATCH")
        self.assertEqual({r["semantic_owner"] for r in self.bundle["records"]}, {"unknown"})

    def test_comment_dispatch_traps_and_literal_names(self):
        includes = [unb64(r["value_bytes_base64"]) for r in self.bundle["records"] if r["kind"] == "include"]
        self.assertIn(b"actual/actual.h", includes)
        self.assertNotIn(b"old.h", includes)
        self.assertNotIn(b"fake.h", includes)
        names = [r["name"] for r in self.bundle["records"] if r["kind"] == "macro-definition"]
        self.assertIn("DEVICE_NAME", names)
        self.assertIn("CONFIG_NAME", names)
        self.assertNotIn("fake", [r["name"] for r in self.bundle["records"] if r["kind"] == "gradle-block"])

    def test_android_argument_and_reference_omissions_rejected(self):
        for kind in ("cmake-argument", "cmake-source-reference", "gradle-token", "config-field-syntax", "config-access", "rc-asset", "rc-opaque"):
            def mutate(b, kind=kind):
                r = next(r for r in b["records"] if r["kind"] == kind)
                b["records"].remove(r)
            self.reject_mutation(mutate)

    def test_bad_byte_span_and_reference_target_rejected(self):
        self.reject_mutation(lambda b: b["records"][0]["evidence"].update(byte_end=999999), "BAD_SPAN")
        def mutate(b):
            r = next(r for r in b["records"] if r["resolution"] == "missing_local")
            r["resolution"] = "resolved_static"
        self.reject_mutation(mutate, "REFERENCE_MISMATCH")

    def test_stale_toolchain_and_fake_approval_rejected(self):
        b = copy.deepcopy(self.bundle)
        b["toolchain"]["files"]["syntax.py"] = "0"*64
        with self.assertRaises(Refusal) as cm:
            current_inputs(self.fixture.root, b)
        self.assertEqual(cm.exception.code, "STALE_TOOLCHAIN")
        self.reject_mutation(lambda b: b["records"][0].update(approval_ref="fixture-only-not-boss-approval"), "SCHEMA_MISMATCH")

    def test_unknown_and_unsupported_addition_are_never_silently_skipped(self):
        f = Fixture()
        try:
            f.write("other/new.gradle.kts", b"fixture-only unsupported build candidate")
            f.write("androidstudio/app/src/main/cpp/orphan.txt", b"file(GLOB HEADERS *.h)\n")
            f.call("add", "--all")
            f.seal()
            b = build(f.root)
            self.assertTrue({"UNSUPPORTED_ADDITION", "UNSUPPORTED_SYNTAX"} <= {d["code"] for d in b["diagnostics"]})
            self.assertEqual(b["status"]["parse_completeness"], "incomplete")
            self.assertTrue(any(r["name"] == "file" for r in b["records"]))
        finally:
            f.close()

    def test_gitlink_never_recursed_or_mislabeled_missing(self):
        f = Fixture()
        try:
            commit = f.call("rev-parse", "HEAD").strip().decode()
            f.call("update-index", "--add", "--cacheinfo", "160000,"+commit+",external-fixture-only")
            f.seal()
            s = Snapshot(f.root)
            self.assertEqual(s.entries[b"external-fixture-only"]["byte_size"], None)
            self.assertEqual(resolve(s, b"src/config.h", b"../external-fixture-only/header.h")[1], "gitlink_unexpanded")
            self.assertFalse(any(p.startswith(b"external-fixture-only/") for p in s.entries))
        finally:
            f.close()

    def test_unsupported_parser_failure_keeps_existing_output(self):
        f = Fixture()
        try:
            b = build(f.root)
            out = atomic_review_bundle(f.root, "fixture-only", b)
            original = documents(load_bundle(out))
            f.write("src/vm/vm.h", b"#if BAD\n#define A 1\n")
            f.call("add", "src/vm/vm.h")
            f.seal()
            with self.assertRaises(Refusal):
                build(f.root)
            self.assertEqual(documents(load_bundle(out)), original)
        finally:
            f.close()

    def test_blob_manifest_discovery_and_classification_tampering(self):
        self.reject_mutation(lambda b: b["manifest"]["entries"].pop(), "DISCOVERY_MISMATCH")
        def bad_hash(b):
            next(e for e in b["manifest"]["entries"] if e["kind"] == "blob")["sha256"] = "0"*64
        self.reject_mutation(bad_hash, "BAD_HASH")
        def bad_parser(b):
            next(e for e in b["manifest"]["entries"] if e["parser"] == "xml")["parser"] = "opaque"
        self.reject_mutation(bad_parser, "CLASSIFICATION_MISMATCH")

    def test_determinism_independent_repo_path_and_locale(self):
        other = Fixture()
        try:
            with mock.patch.dict(os.environ, {"LC_ALL": "C", "TZ": "UTC"}):
                actual = build(other.root)
            self.assertEqual(documents(self.bundle), documents(actual))
        finally:
            other.close()

    def test_path_escape_and_symlink_resolution(self):
        snapshot = Snapshot(self.fixture.root)
        self.assertEqual(resolve(snapshot, b"src/config.h", b"../../outside")[1], "root_escape")
        self.assertEqual(resolve(snapshot, b"src/config.h", b"../assets/link/data")[1], "symlink_unexpanded")
        self.assertEqual(resolve(snapshot, b"src/config.h", b"${SDK}/file")[1], "external_unresolved")

    def test_policy_fixture_cannot_enable_real_publish(self):
        result = production_gate(self.fixture.root, self.bundle, "fixture-only", "real", frontend="gui")
        self.assertEqual((result["exit_code"], result["product_files_written"]), (20, []))
        self.assertTrue(result["blockers"])
        self.assertFalse((self.fixture.root / "NeoCSCP").exists())
        bad = copy.deepcopy(self.bundle)
        bad["pending_gates"] = []
        with self.assertRaises(Refusal):
            production_gate(self.fixture.root, bad, "fixture-only", "real", frontend="gui")

    def test_atomic_refusal_preserves_existing_outputs(self):
        fixture = Fixture()
        try:
            bundle = build(fixture.root)
            destination = atomic_review_bundle(fixture.root, "fixture-only", bundle)
            original = {p.name: p.read_bytes() for p in destination.iterdir()}
            self.assertEqual(documents(load_bundle(destination)), original)
            with self.assertRaises(Refusal) as cm:
                atomic_review_bundle(fixture.root, "fixture-only", bundle)
            self.assertEqual(cm.exception.code, "OUTPUT_EXISTS")
            self.assertEqual({p.name: p.read_bytes() for p in destination.iterdir()}, original)
            # Inject a mutation after writing staged bytes, before rename.
            with self.assertRaises(Refusal) as cm:
                atomic_review_bundle(fixture.root, "stale-fixture-only", bundle,
                                    before_rename=lambda: fixture.write("src/config.h", b"changed"))
            self.assertEqual(cm.exception.code, "STALE_INPUT")
            self.assertFalse((destination.parent / "stale-fixture-only").exists())
            self.assertEqual({p.name: p.read_bytes() for p in destination.iterdir()}, original)
        finally:
            fixture.close()

    def test_path_isolation_and_corrupted_output_refusal(self):
        fixture = Fixture()
        try:
            bundle = build(fixture.root)
            for name in ("../src", "NeoCSCP/res", "/tmp/foo", ".", "x\\y"):
                with self.assertRaises(Refusal):
                    atomic_review_bundle(fixture.root, name, bundle)
            out = atomic_review_bundle(fixture.root, "fixture-only", bundle)
            (out / "syntax.json").write_bytes(b'{"x":1,"x":2}\n')
            with self.assertRaises(Refusal) as cm:
                load_bundle(out)
            self.assertEqual(cm.exception.code, "DUPLICATE_KEY")
            os.symlink(fixture.root / "src", out.parent / "linked")
            with self.assertRaises(Refusal):
                atomic_review_bundle(fixture.root, "linked", bundle)
        finally:
            fixture.close()

    def test_cli_exit_codes_and_partial_status(self):
        f = Fixture()
        try:
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                code = cli(["--root", str(f.root), "inventory", "--name", "cli-fixture-only"])
            self.assertEqual(code, 11)
            self.assertEqual(json.loads(output.getvalue())["code"], "PARTIAL_INVENTORY_SAVED")
            path = str(f.root / "persistent_datas/foundation/cli-fixture-only")
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                code = cli(["--root", str(f.root), "validate", path])
            self.assertEqual(code, 0)
            self.assertEqual(json.loads(output.getvalue())["status"]["build_eligibility"], "not_promotable")
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                code = cli(["--root", str(f.root), "publish", path, "--platform", "fixture-only", "--frontend", "gui", "--machine", "real"])
            self.assertEqual(code, 20)
            self.assertEqual(json.loads(output.getvalue())["code"], "RESOURCE_DECISION_REQUIRED")
        finally:
            f.close()

    def test_staged_changes_are_stale_even_if_worktree_restored(self):
        fixture = Fixture()
        try:
            bundle = build(fixture.root)
            fixture.write("src/config.cpp", b"staged fixture mutation")
            fixture.call("add", "src/config.cpp")
            fixture.write("src/config.cpp", CONFIG_CPP)
            with self.assertRaises(Refusal) as cm:
                current_inputs(fixture.root, bundle)
            self.assertEqual(cm.exception.code, "STALE_INPUT")
        finally:
            fixture.close()

    def test_continuation_ends_at_blank_physical_line(self):
        f = Fixture()
        try:
            f.write("src/vm/actual/actual.h", b'#define VALUE \\\n 1 \\\n\n#define NEXT 2\n')
            # Inspect working bytes in a snapshot-like test double, not commit.
            s = Snapshot(f.root)
            blob = f.root.joinpath("src/vm/actual/actual.h").read_bytes()
            e = s.entries[b"src/vm/actual/actual.h"]
            s.blobs[e["blob_oid"]] = blob
            e["sha256"] = sha(blob)
            rows = Inventory(s)
            rows.cpp(b"src/vm/actual/actual.h")
            self.assertEqual([r["name"] for r in rows.records], ["VALUE", "NEXT"])
            self.assertEqual(unb64(rows.records[0]["evidence"]["raw_bytes_base64"]), blob[:blob.index(b"#define NEXT")])
        finally:
            f.close()


class SamplingTests(unittest.TestCase):
    def test_upscale_nearest_exact_blocks(self):
        pixels = bytes([255,0,0,255, 0,0,255,255])
        actual = resize_rgba(pixels, 2, 1, 4, 2, "nearest", purpose="fixture-only")
        row = pixels[:4]*2 + pixels[4:]*2
        self.assertEqual(actual, row*2)
        self.assertEqual(pixels, bytes([255,0,0,255, 0,0,255,255]))

    def test_downscale_bilinear_oracle_and_mixed_axis_refusal(self):
        pixels = bytes([0,0,0,255, 100,100,100,255, 200,200,200,255, 100,100,100,255])
        self.assertEqual(resize_rgba(pixels, 2, 2, 1, 1, "bilinear", purpose="fixture-only"), bytes([100,100,100,255]))
        for width, height in ((4,1), (1,4), (2,2)):
            with self.assertRaises(Refusal):
                resize_rgba(pixels, 2, 2, width, height, "bilinear", purpose="fixture-only")
        with self.assertRaises(Refusal):
            resize_rgba(pixels, 2, 2, 1, 1, "nearest", purpose="production")


if __name__ == "__main__":
    unittest.main()
