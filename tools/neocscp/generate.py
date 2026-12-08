#!/usr/bin/env python3
"""Run from repository root: python -m tools.neocscp.generate ..."""

import argparse
import json
import sys
from pathlib import Path

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    __package__ = "tools.neocscp"

from .canonical import Refusal
from .pipeline import atomic_review_bundle, build, load_bundle, production_gate, save_resource_labels, save_adjudication, prepare_target, check_config_projection
from .validate import validate


def main(argv=None):
    parser = argparse.ArgumentParser(description="TEM-0049 review-only syntax foundation")
    parser.add_argument("--root", default=".")
    commands = parser.add_subparsers(dest="command", required=True)
    inventory = commands.add_parser("inventory", help="save a partial investigation bundle, never product sources")
    inventory.add_argument("--revision", default="HEAD")
    inventory.add_argument("--name", required=True)
    check = commands.add_parser("validate")
    check.add_argument("bundle")
    lint = commands.add_parser("resource-lint", help="save the single attributed resource label set in persistent/")
    lint.add_argument("bundle")
    adjudicate = commands.add_parser("finalize-resource", help="apply pinned Q1-Q4/RF decisions to the one raw label set")
    adjudicate.add_argument("bundle")
    adjudicate.add_argument("--labels", required=True)
    prepare = commands.add_parser("prepare-target", help="extract literal binding and config facts without profile guesses")
    prepare.add_argument("bundle")
    prepare.add_argument("--profile", required=True)
    config = commands.add_parser("render-config", help="check source-preserving config projection and report precise unknown conditions")
    config.add_argument("bundle")
    config.add_argument("--inventory", required=True)
    config.add_argument("--profile", required=True)
    complete = commands.add_parser("complete-config", help="derive full config with a closed Q4 provider profile and safely extend the exact resource generation")
    complete.add_argument("bundle")
    complete.add_argument("--target-facts", required=True)
    complete.add_argument("--resource-profile", required=True)
    complete.add_argument("--expected-resource-manifest-sha256", required=True)
    publish = commands.add_parser("render-resource", aliases=["publish"], help="render finalized resource declarations as plain source; refuse concrete unknowns")
    publish.add_argument("bundle")
    publish.add_argument("--platform", required=True)
    publish.add_argument("--machine", required=True)
    publish.add_argument("--frontend", required=True, choices=["gui", "headless"])
    publish.add_argument("--labels", help="attributed labels.json; otherwise lint from raw authorities")
    publish.add_argument("--profile", help="explicit production applicability/finalization JSON")
    args = parser.parse_args(argv)
    try:
        root = Path(args.root).resolve(strict=True)
        if args.command == "inventory":
            bundle = build(root, args.revision)
            path = atomic_review_bundle(root, args.name, bundle)
            result = {"code": "PARTIAL_INVENTORY_SAVED", "path": str(path.relative_to(root)),
                      "status": bundle["status"], "record_count": len(bundle["records"]), "exit_code": 11}
        elif args.command == "validate":
            bundle = load_bundle(args.bundle)
            result = {"code": "FOUNDATION_VALIDATED", "checks": validate(root, bundle), "status": bundle["status"], "exit_code": 0}
        elif args.command == "resource-lint":
            result = save_resource_labels(root, load_bundle(args.bundle))
        elif args.command == "finalize-resource":
            from .canonical import strict_load
            result = save_adjudication(root, load_bundle(args.bundle), strict_load(Path(args.labels).read_bytes()))
        elif args.command == "prepare-target":
            from .canonical import strict_load
            result = prepare_target(root, load_bundle(args.bundle), strict_load(Path(args.profile).read_bytes()))
        elif args.command == "complete-config":
            from .canonical import strict_load
            from .config_projection import complete_config
            result = complete_config(root, load_bundle(args.bundle), args.target_facts,
                strict_load(Path(args.resource_profile).read_bytes()), args.expected_resource_manifest_sha256)
        elif args.command == "render-config":
            from .canonical import strict_load
            result = check_config_projection(root, load_bundle(args.bundle), strict_load(Path(args.inventory).read_bytes()), strict_load(Path(args.profile).read_bytes()))
        else:
            from .canonical import strict_load
            labelset = strict_load(Path(args.labels).read_bytes()) if args.labels else None
            profile = strict_load(Path(args.profile).read_bytes()) if args.profile else None
            result = production_gate(root, load_bundle(args.bundle), args.platform, args.machine, labelset, profile, frontend=args.frontend)
        print(json.dumps(result, ensure_ascii=False, sort_keys=True))
        return result["exit_code"]
    except Refusal as exc:
        print(json.dumps({"code": exc.code, "detail": exc.detail, "exit_code": exc.exit_code}, ensure_ascii=False, sort_keys=True))
        return exc.exit_code
    except (OSError, ValueError) as exc:
        print(json.dumps({"code": "IO_OR_INPUT_FAILURE", "detail": str(exc), "exit_code": 12}, ensure_ascii=False))
        return 12


if __name__ == "__main__":
    sys.exit(main())
