"""Independent inventory, adjudicated projections, and atomic publication."""

import os
import platform
import importlib.metadata
import re
import shutil
import stat
import tempfile
from pathlib import Path

from . import VERSION
from .canonical import Refusal, canonical, sha, strict_load, unb64
from .source import Snapshot, git
from .syntax import Inventory
from .validate import validate


GATES = ("Q-ID-01", "Q-CONFIG-01", "Q-SEMANTIC-1278")
FILES = ("manifest.json", "syntax.json", "diagnostics.json", "provenance.json")
INVENTORY_INPUT_FILES = ("__init__.py", "canonical.py", "source.py", "syntax.py", "ini_facts.py", "validate.py", "schemas/foundation.schema.json", "requirements.txt")


def toolchain():
    base = Path(__file__).parent
    paths = sorted(list(base.glob("*.py")) + list((base / "schemas").glob("*.json")) + [base / "requirements.txt"])
    return {"version": VERSION, "python": platform.python_version(),
            "dependencies": {name: importlib.metadata.version(name) for name in ("jsonschema", "attrs", "jsonschema-specifications", "referencing", "rpds-py")},
            "files": {str(p.relative_to(base)): sha(p.read_bytes()) for p in paths}}


def build(root, revision="HEAD"):
    snapshot = Snapshot(root, revision)
    inventory = Inventory(snapshot).run()
    # This foundation preserves raw syntax; it has not implemented all complete
    # M2 namespace projections, config joins, or macro/environment evaluation.
    states = sorted({r["resolution"] for r in inventory.records} - {"not_applicable", "resolved_static"})
    resolution = []
    if "missing_local" in states:
        resolution.append("local_missing")
    if set(states) & {"external_unresolved", "symlink_unexpanded", "gitlink_unexpanded"}:
        resolution.append("external_unresolved")
    if any(d["severity"] == "error" for d in inventory.diagnostics) or "root_escape" in states:
        resolution.append("unsupported")
    bundle = {"schema_version": VERSION, "purpose": "review-only-syntax-foundation",
              "manifest": snapshot.manifest(), "records": inventory.records,
              "diagnostics": inventory.diagnostics, "coverage": inventory.coverage,
              "status": {"parse_completeness": "incomplete", "declaration_fidelity": "unverified",
                         "reference_resolution": resolution or ["resolved_static"],
                         "inventory_usability": "inventory_partial", "build_eligibility": "not_promotable"},
              "pending_gates": list(GATES), "toolchain": toolchain()}
    validate(root, bundle)
    return bundle


def documents(bundle):
    data = {"manifest.json": canonical(bundle["manifest"]),
            "syntax.json": canonical({k: bundle[k] for k in ("schema_version", "purpose", "records", "coverage")}),
            "diagnostics.json": canonical({k: bundle[k] for k in ("diagnostics", "status", "pending_gates")})}
    data["provenance.json"] = canonical({"toolchain": bundle["toolchain"],
                                          "output_sha256": {k: sha(v) for k, v in data.items()}})
    return data


def load_bundle(path):
    path = Path(path)
    if path.is_symlink() or not path.is_dir():
        raise Refusal("PATH_ISOLATION", str(path), 12)
    if {p.name for p in path.iterdir()} != set(FILES):
        raise Refusal("BUNDLE_FILES_MISMATCH", str(path), 10)
    data = {}
    parsed = {}
    for name in FILES:
        p = path / name
        if p.is_symlink() or not p.is_file():
            raise Refusal("PATH_ISOLATION", name, 12)
        data[name] = p.read_bytes()
        parsed[name] = strict_load(data[name])
        if canonical(parsed[name]) != data[name]:
            raise Refusal("NONCANONICAL_JSON", name, 10)
    expected = {name: sha(data[name]) for name in FILES if name != "provenance.json"}
    if parsed["provenance.json"]["output_sha256"] != expected:
        raise Refusal("BAD_HASH", "bundle output hash", 10)
    return {"manifest": parsed["manifest.json"], **parsed["syntax.json"],
            **parsed["diagnostics.json"], "toolchain": parsed["provenance.json"]["toolchain"]}


def current_inputs(root, bundle):
    """A frozen snapshot is valid evidence, but cannot masquerade as current."""
    head = git(root, "rev-parse", "HEAD").strip().decode()
    current = toolchain()
    captured = bundle["toolchain"]
    # The frozen raw inventory is an input to later projections. Its parser,
    # wire format and validator closure remain pinned; changing the resource
    # projection must not cause a 145MB byte-identical inventory copy.
    if any(captured[k] != current[k] for k in ("version", "python", "dependencies")) or any(captured["files"].get(k) != current["files"].get(k) for k in INVENTORY_INPUT_FILES):
        raise Refusal("STALE_TOOLCHAIN", "inventory parser/schema/dependency closure changed", 20)
    if head != bundle["manifest"]["source_commit"]:
        raise Refusal("STALE_INPUT", "HEAD differs from captured source commit", 20)
    # Check all tracked bytes without following any symlink or submodule.
    for entry in bundle["manifest"]["entries"]:
        if entry["kind"] != "blob":
            continue
        raw = unb64(entry["path_bytes_base64"])
        p = os.fsencode(root) + b"/" + raw
        try:
            parent = os.fsencode(root)
            for component in raw.split(b"/")[:-1]:
                parent += b"/" + component
                if stat.S_ISLNK(os.lstat(parent).st_mode):
                    raise Refusal("STALE_INPUT", entry["path_bytes_base64"], 20)
            if entry["mode"] == "120000":
                content = os.readlink(p)
            else:
                mode = os.lstat(p).st_mode
                if not stat.S_ISREG(mode) or bool(mode & stat.S_IXUSR) != (entry["mode"] == "100755"):
                    raise Refusal("STALE_INPUT", entry["path_bytes_base64"], 20)
                content = Path(os.fsdecode(p)).read_bytes()
            if sha(content) != entry["sha256"]:
                raise Refusal("STALE_INPUT", entry["path_bytes_base64"], 20)
        except OSError as exc:
            raise Refusal("STALE_INPUT", entry["path_bytes_base64"], 20) from exc
    # New tracked additions/deletions also invalidate the observed input tuple.
    tracked = {}
    for row in git(root, "ls-files", "--stage", "-z").split(b"\0"):
        if row:
            metadata, path = row.split(b"\t", 1)
            mode, oid, stage = metadata.decode().split()
            if stage != "0" or path in tracked:
                raise Refusal("STALE_INPUT", "unmerged index", 20)
            tracked[path] = (mode, oid)
    expected = {unb64(e["path_bytes_base64"]): (e["mode"], e["blob_oid"]) for e in bundle["manifest"]["entries"] if e["kind"] != "tree"}
    if tracked != expected:
        raise Refusal("STALE_INPUT", "index tuple changed", 20)


def safe_output(root, name):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,79}", name):
        raise Refusal("PATH_ISOLATION", "bundle name must be a single safe component", 12)
    root = Path(root).resolve(strict=True)
    parent = root
    for component in ("persistent_datas", "foundation"):
        parent = parent / component
        if parent.is_symlink():
            raise Refusal("PATH_ISOLATION", str(parent), 12)
        parent.mkdir(exist_ok=True)
        if not parent.is_dir():
            raise Refusal("PATH_ISOLATION", str(parent), 12)
    return parent / name


def atomic_review_bundle(root, name, bundle, before_rename=None):
    """New review directories only; existing outputs are never replaced.

    Validation and source rechecking happen before the final rename. A crash
    before rename leaves only an unreferenced staging directory, never a partly
    visible bundle. The namespace lock makes cooperative writers serialize.
    """
    destination = safe_output(root, name)
    parent = destination.parent
    lock = parent / ".write-lock"
    try:
        lock.mkdir()
    except FileExistsError as exc:
        raise Refusal("OUTPUT_LOCKED", str(lock), 12) from exc
    stage = None
    try:
        if destination.exists() or destination.is_symlink():
            raise Refusal("OUTPUT_EXISTS", str(destination), 12)
        validate(root, bundle)
        current_inputs(root, bundle)
        stage = Path(tempfile.mkdtemp(prefix=".staging-", dir=parent))
        for name, data in documents(bundle).items():
            with (stage / name).open("xb") as stream:
                stream.write(data)
                stream.flush()
                os.fsync(stream.fileno())
        # Re-read actual serialized output, not only the pre-serialization AST.
        validate(root, load_bundle(stage))
        if before_rename:
            before_rename()
        current_inputs(root, bundle)
        if destination.exists() or destination.is_symlink():
            raise Refusal("OUTPUT_EXISTS", str(destination), 12)
        os.rename(stage, destination)
        stage = None
        directory_fd = os.open(parent, os.O_RDONLY)
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
        return destination
    finally:
        if stage is not None:
            shutil.rmtree(stage)
        lock.rmdir()


def production_gate(root, bundle, platform_name, machine, labelset=None, profile=None, *, frontend):
    """Inspect actual resource applicability/finalization, not a blanket gate.

    Boss ruling authorizes resource rendering. Config adoption is a separate
    operation, and is not rejected just because resource numbering was pending.
    """
    if frontend != "gui":
        raise Refusal("FRONTEND_GENERATION_NOT_AUTHORIZED", str(frontend), 20)
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]*", platform_name) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]*", machine):
        raise Refusal("PATH_ISOLATION", "platform/machine", 12)
    validate(root, bundle)
    current_inputs(root, bundle)
    from .resources import lint_resources, validate_resources, render_plain
    if labelset is None:
        labelset = lint_resources(root, bundle)
    validate_resources(root, bundle, labelset)
    if profile is None:
        profile = {"scope": "production", "platform": platform_name, "frontend": frontend, "machine": machine,
                   "macro_states": {}, "finalization_decisions": {}, "approved_alias_sets": []}
    if profile["scope"] != "production" or (profile["platform"], profile["frontend"], profile["machine"]) != (platform_name, frontend, machine):
        raise Refusal("FIXTURE_POLICY_FORBIDDEN", "publication requires matching production profile", 20)
    rendered = render_plain(labelset, profile)
    result = {k: v for k, v in rendered.items() if k != "files"}
    result.update(platform=platform_name, frontend=frontend, machine=machine, source_commit=bundle["manifest"]["source_commit"],
                  source_tree=bundle["manifest"]["source_tree"], declared_input_digest=bundle["manifest"]["declared_input_digest"],
                  product_files_written=[], adoption_performed=False)
    if rendered["exit_code"]:
        return result
    from .resource_validation import validate_plain_output
    validate_plain_output(labelset, profile, rendered)
    files = rendered["files"]
    manifest = {"labelset_digest": rendered["labelset_digest"], "profile_digest": rendered["profile_digest"],
                "projection_version": "0.2.0-Q1Q4-RF",
                "identity": rendered["identity"], "producer_toolchain": toolchain(),
                "adjudication": profile.get("adjudication", {}).get("authorization"),
                "limited_numeric_changes": profile.get("adjudication", {}).get("limited_numeric_changes", []),
                "symbol_provenance": rendered["symbol_provenance"], "output_sha256": {k: sha(v) for k, v in files.items()},
                "source_commit": bundle["manifest"]["source_commit"], "adoption_performed": False}
    files["resource-generation-manifest.json"] = canonical(manifest)
    destination = atomic_new_tree(root, ("NeoCSCP", "src", platform_name, machine), files,
                                  lambda: current_inputs(root, bundle))
    result["product_files_written"] = [str((destination / name).relative_to(Path(root).resolve())) for name in files]
    return result


def save_adjudication(root, bundle, labelset):
    from .adjudication import finalize_catalog, validate_finalization, make_profile, signature_inventory
    from .resources import validate_resources
    validate(root, bundle)
    current_inputs(root, bundle)
    validate_resources(root, bundle, labelset)
    catalog = finalize_catalog(root, labelset)
    checks = validate_finalization(labelset, catalog, root)
    profile = make_profile(labelset, catalog, root)
    signatures = signature_inventory(Snapshot(root, bundle["manifest"]["source_commit"]))
    files = {"catalog.json": canonical(catalog), "medamap-signatures.json": canonical(signatures),
             "profiles/wasm/gui/x1turbo.json": canonical(profile)}
    files["provenance.json"] = canonical({"producer_toolchain": toolchain(), "input_inventory_toolchain": bundle["toolchain"],
                                           "inventory_input_files": list(INVENTORY_INPUT_FILES),
                                           "output_sha256": {name: sha(data) for name, data in files.items()}})
    destination = atomic_new_tree(root, ("persistent", "resource-labels", "finalized"), files, lambda: current_inputs(root, bundle))
    return {"code": "RESOURCE_FINALIZATION_SAVED", "exit_code": 0, "path": str(destination.relative_to(Path(root).resolve())),
            "checks": checks, "medamap_signature_occurrences": len(signatures["occurrences"])}


def prepare_target(root, bundle, profile):
    from .targets import target_identity, machine_binding, validate_binding, config_profile, config_inventory, validate_config_inventory, validate_target_schema
    validate(root, bundle)
    current_inputs(root, bundle)
    target = target_identity(profile["platform"], profile["frontend"], profile["machine"])
    if target["frontend"] != "gui":
        raise Refusal("FRONTEND_GENERATION_NOT_AUTHORIZED", "headless is model-only", 20)
    binding = machine_binding(bundle, target)
    binding_checks = validate_binding(root, bundle, binding)
    cfg_profile = config_profile(bundle, binding, profile)
    cfg = config_inventory(root, bundle, target, cfg_profile)
    config_checks = validate_config_inventory(root, bundle, cfg, cfg_profile)
    validate_target_schema("machine-binding", binding)
    validate_target_schema("config-inventory", cfg)
    validate_target_schema("config-profile", cfg_profile)
    files = {"machine-binding.json": canonical(binding), "config-inventory.json": canonical(cfg), "config-profile.json": canonical(cfg_profile)}
    files["manifest.json"] = canonical({"identity": target, "source_manifest_digest": bundle["manifest"]["declared_input_digest"],
                                       "producer_toolchain": toolchain(), "output_sha256": {k: sha(v) for k, v in files.items()},
                                       "effective_build_profile_resolved": False, "build_adoption_performed": False})
    destination = atomic_new_tree(root, ("persistent_datas", "neo", target["platform"], target["frontend"], target["machine"]), files, lambda: current_inputs(root, bundle))
    return {"code": "TARGET_FACTS_SAVED", "exit_code": 0, "path": str(destination.relative_to(Path(root).resolve())), "identity": target,
            "binding_checks": binding_checks, "config_checks": config_checks,
            "known_config_macros": len(cfg_profile["macro_states"]), "unresolved_config_macros": sum(m["state"] == "unknown" for m in cfg["macro_inventory"])}


def check_config_projection(root, bundle, inventory, profile):
    from .targets import validate_config_inventory, validate_target_schema, config_generation_plan
    validate(root, bundle)
    current_inputs(root, bundle)
    if profile.get("scope") != "production":
        raise Refusal("FIXTURE_POLICY_FORBIDDEN", "config product check requires production provenance", 20)
    validate_target_schema("config-inventory", inventory)
    validate_target_schema("config-profile", profile)
    validate_config_inventory(root, bundle, inventory, profile)
    result = config_generation_plan(bundle, inventory, profile)
    if not result["exit_code"]:
        result = {k: v for k, v in result.items() if k != "files"} | {"code": "CONFIG_WHOLE_TARGET_PUBLISH_REQUIRED", "exit_code": 20,
                "review_output_sha256": {k: sha(v) for k, v in result["files"].items()}, "product_files_written": []}
    else:
        result = {k: v for k, v in result.items() if k != "files"} | {"product_files_written": []}
    return result


def atomic_new_tree(root, components, files, recheck):
    """Publish a new isolated directory; never overwrite an existing target."""
    root = Path(root).resolve(strict=True)
    parent = root
    for component in components[:-1]:
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]*", component):
            raise Refusal("PATH_ISOLATION", component, 12)
        parent = parent / component
        if parent.is_symlink():
            raise Refusal("PATH_ISOLATION", str(parent), 12)
        parent.mkdir(exist_ok=True)
    name = components[-1]
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]*", name):
        raise Refusal("PATH_ISOLATION", name, 12)
    destination, lock = parent / name, parent / ".publish-lock"
    try:
        lock.mkdir()
    except FileExistsError as exc:
        raise Refusal("OUTPUT_LOCKED", str(lock), 12) from exc
    stage = None
    try:
        if destination.exists() or destination.is_symlink():
            raise Refusal("OUTPUT_EXISTS", str(destination), 12)
        recheck()
        stage = Path(tempfile.mkdtemp(prefix=".staging-", dir=parent))
        for filename, content in files.items():
            parts = filename.split("/")
            if any(p in ("", ".", "..") or "\\" in p for p in parts) or filename.startswith("/"):
                raise Refusal("PATH_ISOLATION", filename, 12)
            p = stage.joinpath(*parts)
            p.parent.mkdir(parents=True, exist_ok=True)
            with p.open("xb") as stream:
                stream.write(content)
                stream.flush()
                os.fsync(stream.fileno())
            if p.read_bytes() != content:
                raise Refusal("BAD_HASH", filename, 12)
        recheck()
        if destination.exists() or destination.is_symlink():
            raise Refusal("OUTPUT_EXISTS", str(destination), 12)
        os.rename(stage, destination)
        stage = None
        fd = os.open(parent, os.O_RDONLY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)
        return destination
    finally:
        if stage is not None:
            shutil.rmtree(stage)
        lock.rmdir()


def save_resource_labels(root, bundle):
    from .resources import lint_resources, validate_resources
    validate(root, bundle)
    current_inputs(root, bundle)
    labels = lint_resources(root, bundle)
    checks = validate_resources(root, bundle, labels)
    files = {"labels.json": canonical(labels)}
    files["provenance.json"] = canonical({"source_manifest_digest": bundle["manifest"]["declared_input_digest"],
                                          "labels_sha256": sha(files["labels.json"]), "toolchain": bundle["toolchain"]})
    destination = atomic_new_tree(root, ("persistent", "resource-labels"), files, lambda: current_inputs(root, bundle))
    return {"code": "RESOURCE_LABELSET_SAVED", "exit_code": 0, "path": str(destination.relative_to(Path(root).resolve())),
            "checks": checks, "product_policy_finalized": False}
