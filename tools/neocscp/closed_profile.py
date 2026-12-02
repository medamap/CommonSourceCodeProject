"""An explicitly closed, preprocessing-only wasm/gui/x1turbo provider profile.

This defines new projection inputs; it does not reconstruct historical builds,
select a wasm ABI for a binary, or invent SDK/host-port/type implementations.
"""

import re
import subprocess
import tempfile
from pathlib import Path

from .canonical import Refusal, b64, canonical, sha, unb64
from .source import Snapshot, resolve
from .syntax import mask_comments
from .validate import oracle_directives, require


CLANG = "/usr/bin/clang"
BASE_ARGS = ["--target=wasm32-unknown-unknown", "-std=c++17", "-x", "c++"]
PROFILE_BASIS = ["datastore/m4/TEM-0049/adjudication-mint-20261122.md",
                 "datastore/m4/TEM-0049/operator-review-config-completion.md",
                 "datastore/m4/TEM-0026/03-render-gui-design.md",
                 "datastore/m4/TEM-0026/09-integration-contract.md"]


def run(args, cwd=None, data=None):
    result = subprocess.run([CLANG, *args], cwd=cwd, input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode:
        raise Refusal("CONFIG_PREPROCESS_PROVIDER_FAILURE", result.stderr.decode("utf-8", "replace"), 20)
    return result.stdout, result.stderr


def macro_definitions(data):
    result = {}
    for line in data.splitlines():
        m = re.match(rb"#define\s+([A-Za-z_]\w*)(.*)", line)
        if m:
            result[m[1].decode()] = m[2].strip().decode("ascii")
    return result


def provider_closure(snapshot, binding):
    selected = {unb64(b["header_path_bytes_base64"]) for b in binding["bindings"] if b["resolution"] == "resolved_static"}
    pending = [b"src/config.cpp", b"src/config.h"]
    local, external, ignored = {}, set(), []
    while pending:
        path = pending.pop()
        if path in local:
            continue
        if path not in snapshot.entries or snapshot.entries[path]["mode"] not in ("100644", "100755"):
            raise Refusal("CONFIG_PROVIDER_MISSING", b64(path), 20)
        local[path] = snapshot.read(path)
        for start, end, command, value in oracle_directives(local[path]):
            if command != "include":
                continue
            quoted = re.fullmatch(rb'"([^"\n]+)"', value)
            angled = re.fullmatch(rb"<([^>\n]+)>", value)
            if angled:
                name = angled[1].decode("ascii")
                if name.startswith("/") or ".." in name.split("/"):
                    raise Refusal("CONFIG_PROVIDER_PATH_ESCAPE", name, 20)
                external.add(name)
            elif quoted:
                target64, state = resolve(snapshot, path, quoted[1])
                target = unb64(target64) if target64 is not None else None
                if path == b"src/vm/vm.h" and target not in selected:
                    ignored.append({"source": path.decode(), "byte_start": start, "target": target.decode() if target else None,
                                    "basis": "one-machine literal build/dispatch identity; nonselected VM provider excluded"})
                    continue
                if state != "resolved_static":
                    raise Refusal("CONFIG_PROVIDER_MISSING", quoted[1].decode("ascii", "replace")+": "+state, 20)
                pending.append(target)
            else:
                raise Refusal("CONFIG_DYNAMIC_PROVIDER_UNRESOLVED", b64(value), 20)
    return local, sorted(external), ignored


def write_mirror(directory, local, external):
    directory = Path(directory)
    for path, content in local.items():
        p = directory / path.decode()
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(content)
    neutral = directory / "neutral-system-headers"
    neutral.mkdir()
    for name in external:
        p = neutral / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b"/* preprocessing-only neutral external macro provider; not a type/SDK implementation */\n")
    return neutral


def build_closed_profile(root, snapshot, binding, resource_profile):
    target = binding["identity"]
    if target != {"platform": "wasm", "frontend": "gui", "machine": "x1turbo"}:
        raise Refusal("CONFIG_CLOSED_PROFILE_NOT_AUTHORIZED", str(target), 20)
    from .adjudication import validate_profile_adjudication
    # Actual Q1-Q4 profile is pinned. This does not promote fixture policies.
    from .canonical import strict_load
    labels = strict_load((Path(root)/"persistent/resource-labels/labels.json").read_bytes())
    validate_profile_adjudication(labels, resource_profile)
    selectors = sorted({b["selector"] for b in binding["bindings"]})
    if len(selectors) != 1:
        raise Refusal("CONFIG_MACHINE_PROVIDER_AMBIGUOUS", str(selectors), 20)
    local, external, ignored = provider_closure(snapshot, binding)
    builtin_raw, _ = run([*BASE_ARGS, "-dM", "-E", "-"], data=b"")
    builtins = macro_definitions(builtin_raw)
    if "_WIN32" in builtins or "__ANDROID__" in builtins or "__wasm__" not in builtins:
        raise Refusal("CONFIG_PLATFORM_PROBE_MISMATCH", "candidate wasm predefine facts", 20)
    # These optional legacy frontend/shared-library providers are absent from
    # this newly declared Neo GUI provider set. Their source/design proof is
    # recorded; no old MSBuild/Gradle inherited flags are silently imported.
    excluded = ["_USE_AGAR", "_USE_QT", "USE_SHARED_DLL"]
    seeds = ["-D"+selectors[0]+"=1", *["-U"+m for m in excluded], "-U__ANDROID__", "-U_WIN32"]
    with tempfile.TemporaryDirectory(prefix="tem0049-profile-preprocess-") as tmp:
        neutral = write_mirror(tmp, local, external)
        result, stderr = run([*BASE_ARGS, *seeds, "-nostdinc", "-I", str(neutral), "-dM", "-E", "src/config.cpp"], cwd=tmp)
    final = macro_definitions(result)
    # Enumerate every consumed condition identifier and every local definition,
    # not just positive definitions in the selected VM header.
    consumed, candidates, provider_conditions = {}, {}, []
    for path, raw in sorted(local.items()):
        for start, end, command, value in oracle_directives(raw):
            if command == "define":
                m = re.match(rb"([A-Za-z_]\w*)", value)
                if m:
                    candidates.setdefault(m[1].decode(), []).append({"path": path.decode(), "byte_start": start, "byte_end": end, "source_sha256": sha(raw), "raw_bytes_base64": b64(raw[start:end])})
            if command in ("if", "ifdef", "ifndef", "elif"):
                provider_conditions.append({"path": path.decode(), "byte_start": start, "byte_end": end,
                                            "expression_bytes_base64": b64(value), "config_consumer": path in (b"src/config.cpp", b"src/config.h"),
                                            "scope": "sequential preprocessing provider program; final macro state is not the state before each include guard"})
                for name in re.findall(rb"\b[A-Za-z_]\w*\b", value):
                    if name != b"defined":
                        consumed.setdefault(name.decode(), []).append({"path": path.decode(), "byte_start": start, "byte_end": end})
    names = sorted(set(consumed) | set(candidates) | set(selectors) | {"__ANDROID__", "_WIN32", *excluded})
    states, proof = {}, {}
    for name in names:
        states[name] = {"defined": name in final, "value": final.get(name)}
        proof[name] = {"basis": "result of exhaustive declared source/compile providers" if name in final else "explicitly absent from closed declared providers after preprocessing; not a missing-key default",
                       "consumed_at": consumed.get(name, []), "definition_candidates": candidates.get(name, []),
                       "compiler_predefined": name in builtins, "optional_provider_excluded": name in excluded}
    basis = [{"path": name, "sha256": sha((Path(root)/name).read_bytes())} for name in PROFILE_BASIS]
    version, _ = run(["--version"])
    version = "\n".join(line for line in version.decode().splitlines() if not line.startswith("InstalledDir:"))
    return {"schema_version": "0.2.0-closed-config-profile", "scope": "production", **target,
            "macro_states": states, "macro_evidence": proof,
            "provider_closure": {"closed": True, "kind": "new-Q4-source-projection-inputs; not historical build reconstruction",
                "local_files": [{"path": path.decode(), "sha256": sha(raw), "blob_oid": snapshot.entries[path]["blob_oid"]} for path, raw in sorted(local.items())],
                "external_macro_providers": [{"include": name, "contract": "preprocessing-neutral for project config-option namespace; actual host/type/SDK provider remains a build dependency"} for name in external],
                "excluded_vm_includes": ignored, "excluded_legacy_components": excluded, "compile_arguments": [*BASE_ARGS, *seeds],
                "basis": basis, "provider_conditions": provider_conditions, "unknown_generic_profiles_closed": False},
            "compiler_evidence": {"version": version, "binary_sha256": sha(Path(CLANG).resolve().read_bytes()),
                                  "predefines_sha256": sha(builtin_raw), "final_macro_dump_sha256": sha(result), "predefine_count": len(builtins),
                                  "predefines_bytes_base64": b64(builtin_raw), "final_macro_dump_bytes_base64": b64(result),
                                  "phase": "preprocessing only; no wasm binary, ABI, portable encoding or runtime validation", "diagnostic_bytes_base64": b64(stderr)},
            "source_manifest_digest": binding["source_manifest_digest"], "old_14_profiles_modified": False,
            "config_owner_range_migration_policy_adopted": False}


def validate_closed_profile(root, snapshot, binding, resource_profile, profile):
    # Re-run the independent compiler/provider closure, not a hand-written
    # undefined allowlist. Altered provider bytes/flags/rows are rejected.
    expected = build_closed_profile(root, snapshot, binding, resource_profile)
    if profile != expected:
        raise Refusal("CONFIG_CLOSED_PROFILE_MISMATCH", "provider closure/compile facts/complete macro state proof", 10)
    return {"provider_files": len(profile["provider_closure"]["local_files"]),
            "consumed_config_macros": sum(any(x["path"] in ("src/config.h", "src/config.cpp") for x in p["consumed_at"]) for p in profile["macro_evidence"].values()),
            "consumed_provider_macros": sum(bool(p["consumed_at"]) for p in profile["macro_evidence"].values()),
            "known_macro_rows": len(profile["macro_states"]), "unknown_generic_profiles_changed": False}


def validate_preprocessed_equivalence(snapshot, binding, profile, generated, generated_root):
    local, external, _ = provider_closure(snapshot, binding)
    args = profile["provider_closure"]["compile_arguments"]
    comparisons = []
    with tempfile.TemporaryDirectory(prefix="tem0049-token-oracle-") as tmp:
        neutral = write_mirror(tmp, local, external)
        for path, content in generated.items():
            out = Path(tmp) / generated_root / path
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(content)
        # Token oracle is clang's preprocessing of original vs derived sources,
        # with identical explicit providers. No compiler type/ABI checks implied.
        token = re.compile(rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[A-Za-z_]\w*|[0-9]+(?:\.[0-9]+)?|[^\s]')
        for original, output in (("src/config.h", generated_root+"/src/config.h"), ("src/config.cpp", generated_root+"/src/config.cpp")):
            outputs = []
            for filename in (original, output):
                raw, _ = run([*args, "-nostdinc", "-I", str(neutral), "-E", "-P", filename], cwd=tmp)
                outputs.append(token.findall(raw))
            if outputs[0] != outputs[1]:
                a, b = outputs
                mismatch = next((i for i, pair in enumerate(zip(a, b)) if pair[0] != pair[1]), min(len(a), len(b)))
                raise Refusal("CONFIG_PREPROCESSED_TOKEN_MISMATCH", f"{original}: token {mismatch}, {a[mismatch:mismatch+5]!r} vs {b[mismatch:mismatch+5]!r}", 10)
            comparisons.append({"original": original, "generated": output, "token_count": len(outputs[0]), "token_digest": sha(canonical([b64(t) for t in outputs[0]])), "comparison": "ordered-expanded-token-exact"})
    return comparisons
