"""Complete guarded config generation, separate from historical scalar probes."""

from pathlib import Path
import json

import jsonschema

from .canonical import Refusal, b64, canonical, sha, strict_load, unb64
from .closed_profile import build_closed_profile, validate_closed_profile, validate_preprocessed_equivalence
from .guarded_config import build_ir, validate_ir, project
from .source import Snapshot
from .validate import require, oracle_directives


def validate_schema(name, data):
    schema = json.loads((Path(__file__).parent/'schemas'/(name+'.schema.json')).read_bytes())
    try:
        jsonschema.Draft202012Validator(schema).validate(data)
    except jsonschema.ValidationError as exc:
        raise Refusal('CONFIG_SCHEMA_MISMATCH', str(exc), 10) from exc


def selected_ledger(inventory, irs, projections):
    """Join each typed fact to its exact significant source-token occurrence set.

    All alternatives remain in the ledger. A selected fact is retained at its
    original control-flow position, rather than emitted as a flat assignment.
    """
    by_path = {ir['path_bytes_base64']: (ir, projection) for ir, projection in zip(irs, projections)}
    rows = []
    for kind, key in [('field', 'declarations'), ('default', 'default_assignments'), ('ini-call', 'ini_calls')]:
        for fact in inventory[key]:
            e = fact['evidence']
            ir, projection = by_path[e['path_bytes_base64']]
            selected = set(projection['selected_token_ids'])
            ids = [t['id'] for t in ir['tokens'] if t['kind'] not in ('space', 'comment', 'directive') and t['evidence']['byte_start'] >= e['byte_start'] and t['evidence']['byte_end'] <= e['byte_end']]
            require(bool(ids), 'CONFIG_FACT_COVERAGE', fact.get('id', fact.get('record_id')))
            present = [t for t in ids if t in selected]
            require(not present or len(present) == len(ids), 'CONFIG_FACT_PARTIAL_SELECTION', fact.get('id', fact.get('record_id')))
            rows.append({'kind': kind, 'fact': fact, 'source_token_ids': ids, 'selected': bool(present),
                         'render_rule': 'retain source fragment in original function/control-flow position'})
    return {'schema_version': '0.1.0-selected-config-ledger', 'rows': rows,
            'source_policy_changes': False, 'loop_flattening_performed': False,
            'raw_scalar_projector_limitations_superseded_by': 'full-coverage guarded translation IR and ordered expanded-token comparison'}


def validate_output(ir, projection):
    """Verify every rendered byte's source fragment or explicit include rewrite."""
    by_id = {t['id']: t for t in ir['tokens']}
    data = projection['bytes']
    offset = 0
    expected_ids = []
    for row in projection['output_map']:
        require(row['output_byte_start'] == offset and row['output_byte_end'] > offset, 'CONFIG_OUTPUT_COVERAGE', 'gap/overlap')
        token = by_id[row['source_token_id']]
        raw = unb64(token['evidence']['raw_bytes_base64'])
        op = row['operation']
        if op == 'source-include-guard-to-pragma-once':
            expected = b'#pragma once\n'
        elif op == 'resolved-relative-include':
            edge = next(e for e in projection['include_edges'] if e['directive_id'] == token['id'])
            expected = ('#include "'+edge['rendered_literal']+'"\n').encode()
            expected_ids.append(token['id'])
        else:
            require(op in ('source-fragment', 'source-directive'), 'CONFIG_OUTPUT_OPERATION', op)
            expected = raw
            expected_ids.append(token['id'])
        require(data[offset:row['output_byte_end']] == expected, 'CONFIG_OUTPUT_FRAGMENT_MISMATCH', token['id'])
        offset = row['output_byte_end']
    require(offset == len(data) and expected_ids == projection['selected_token_ids'], 'CONFIG_OUTPUT_COVERAGE', 'tail/ordered selected token list')
    require(not any(d[2] in ('if','ifdef','ifndef','elif','else','endif') for d in oracle_directives(data)), 'CONFIG_OUTPUT_BRANCH_REMAINS', 'plain derived config required')
    require(sha(data) != ir['source_sha256'], 'CONFIG_UNCHANGED_SOURCE_BLOB', projection['generated_path'])
    return {'output_bytes': len(data), 'source_fragments': len(projection['output_map']), 'plain_branch_selection': True}


def complete_config(root, bundle, facts_path, resource_profile, expected_resource_manifest_sha256):
    from .pipeline import current_inputs, toolchain, atomic_new_tree
    from .targets import validate_binding, validate_config_inventory, validate_target_schema
    from .generation_transaction import inspect_resource_generation, add_config_transaction
    from .resource_validation import validate_plain_output
    from .resources import render_plain
    root = Path(root).resolve(strict=True)
    facts_path = Path(facts_path)
    # Read only the exact saved target-fact set, pinned by its manifest.
    require(not facts_path.is_symlink() and facts_path.is_dir(), 'PATH_ISOLATION', str(facts_path))
    payload = {}
    for name in ('machine-binding.json', 'config-inventory.json', 'config-profile.json', 'manifest.json'):
        p = facts_path/name
        require(p.is_file() and not p.is_symlink(), 'PATH_ISOLATION', str(p))
        payload[name] = p.read_bytes()
    fact_manifest = strict_load(payload['manifest.json'])
    require(fact_manifest['output_sha256'] == {n: sha(v) for n,v in payload.items() if n != 'manifest.json'}, 'BAD_HASH', 'target facts')
    facts_digest = sha(canonical({n:sha(v) for n,v in payload.items()}))
    binding, inventory, historical_profile = [strict_load(payload[n]) for n in ('machine-binding.json','config-inventory.json','config-profile.json')]
    identity = binding['identity']
    require(identity == {'platform':'wasm','frontend':'gui','machine':'x1turbo'}, 'CONFIG_CLOSED_PROFILE_NOT_AUTHORIZED', str(identity))
    current_inputs(root,bundle)
    for name, data in [('machine-binding', binding), ('config-inventory',inventory), ('config-profile',historical_profile)]:
        validate_target_schema(name,data)
    binding_checks = validate_binding(root,bundle,binding)
    inventory_checks = validate_config_inventory(root,bundle,inventory,historical_profile)
    snapshot = Snapshot(root,bundle['manifest']['source_commit'])
    generated_root = 'NeoCSCP/src/wasm/x1turbo'
    target = root/generated_root
    existing = inspect_resource_generation(target,identity,expected_resource_manifest_sha256)
    labels_bytes = (root/'persistent/resource-labels/labels.json').read_bytes()
    labels = strict_load(labels_bytes)
    # Independent resource validator verifies the preserved on-disk content;
    # never regenerate or change resource in the config upgrade.
    rendered = render_plain(labels,resource_profile)
    require(rendered['exit_code'] == 0, 'RESOURCE_PROFILE_REQUIRED', str(rendered['code']))
    rendered['files'] = {'src/res/resource.h': existing['src/res/resource.h']}
    resource_checks = validate_plain_output(labels,resource_profile,rendered)
    profile = build_closed_profile(root,snapshot,binding,resource_profile)
    validate_schema('closed-config-profile',profile)
    profile_checks = validate_closed_profile(root,snapshot,binding,resource_profile,profile)
    irs, projections, ir_checks, output_checks = [], [], [], []
    for name in ('config.h','config.cpp'):
        ir = build_ir(snapshot,('src/'+name).encode())
        validate_schema('guarded-config-ir',ir)
        ir_checks.append(validate_ir(snapshot,ir))
        projection = project(ir,profile,snapshot,generated_root+'/src/'+name)
        validate_schema('config-projection',{k:v for k,v in projection.items() if k != 'bytes'})
        output_checks.append(validate_output(ir,projection))
        irs.append(ir); projections.append(projection)
    generated = {'src/'+name: p['bytes'] for name,p in zip(('config.h','config.cpp'),projections)}
    oracle = validate_preprocessed_equivalence(snapshot,binding,profile,generated,generated_root)
    ledger = selected_ledger(inventory,irs,projections)
    validate_schema('selected-config-ledger',ledger)
    checks = {'binding':binding_checks,'typed_inventory':inventory_checks,'closed_profile':profile_checks,
              'full_source_ir':ir_checks,'rendered_fragments':output_checks,'independent_clang_ordered_tokens':oracle,
              'resource_preserved_validation':resource_checks,
              'fact_selection_counts': {kind:{'total':sum(r['kind']==kind for r in ledger['rows']), 'selected':sum(r['kind']==kind and r['selected'] for r in ledger['rows'])} for kind in ('field','default','ini-call')}}
    files = {'config-profile.json':canonical(profile), 'selected-ledger.json':canonical(ledger), 'validation.json':canonical(checks)}
    for name,ir,projection in zip(('config.h','config.cpp'),irs,projections):
        files[name+'.ir.json'] = canonical(ir)
        files[name+'.projection.json'] = canonical({k:v for k,v in projection.items() if k != 'bytes'})
    captured_toolchain = toolchain()
    files['manifest.json'] = canonical({'identity':identity,'source_commit':snapshot.commit,'source_tree':snapshot.tree,
                'source_manifest_digest':bundle['manifest']['declared_input_digest'],'producer_toolchain':captured_toolchain,
                'prior_target_facts_digest':facts_digest,'resource_profile_digest':sha(canonical(resource_profile)),
                'expected_resource_manifest_sha256':expected_resource_manifest_sha256,
                'output_sha256':{n:sha(v) for n,v in files.items()},'generated_config_sha256':{n:sha(v) for n,v in generated.items()},
                'build_adoption_performed':False,'compiler_scope':'preprocessing only; no wasm binary/ABI/host-port/type/encoding/runtime certification'})
    dataset_components = ('persistent_datas','neo','wasm','gui','x1turbo','config-complete-v1')
    dataset_path = root.joinpath(*dataset_components)
    generated['generation-manifest.json'] = canonical({'identity':identity,'source_commit':snapshot.commit,'source_tree':snapshot.tree,
                'producer_toolchain':captured_toolchain,'config_dataset':str(dataset_path.relative_to(root)),
                'config_dataset_manifest_sha256':sha(files['manifest.json']),
                'preserved_resource_sha256':{n:sha(v) for n,v in existing.items()},
                'output_sha256':{n:sha(v) for n,v in generated.items()},'adoption_performed':False,
                'dependencies':profile['provider_closure']['external_macro_providers'],
                'include_edges':[e for p in projections for e in p['include_edges']],
                'limits':'source projection/preprocessing equivalence only; host types/SDK/build integration unresolved; Q-CONFIG future policy and Q-CORE not adopted'})
    def recheck():
        current_inputs(root,bundle)
        require(toolchain() == captured_toolchain, 'STALE_TOOLCHAIN', 'config producer changed')
        require(all((facts_path/n).read_bytes() == v for n,v in payload.items()),'STALE_INPUT','target fact ledger changed')
        require((root/'persistent/resource-labels/labels.json').read_bytes() == labels_bytes,'STALE_INPUT','raw resource labels changed')
        validate_closed_profile(root,snapshot,binding,resource_profile,profile)
    # Save the reviewable dataset first. A later product refusal leaves it as
    # evidence, never removes it. An identical existing dataset supports retry.
    if dataset_path.exists():
        require(not dataset_path.is_symlink() and {p.name for p in dataset_path.iterdir()} == set(files), 'CONFIG_DATASET_EXISTS_DIFFERENT',str(dataset_path))
        require(all(not (dataset_path/n).is_symlink() and (dataset_path/n).is_file() and (dataset_path/n).read_bytes() == v for n,v in files.items()),'CONFIG_DATASET_EXISTS_DIFFERENT',str(dataset_path))
    else:
        atomic_new_tree(root,dataset_components,files,recheck)
    def final_recheck():
        recheck()
        require(all((dataset_path/n).read_bytes() == v for n,v in files.items()),'STALE_INPUT','config dataset changed')
    transaction = add_config_transaction(root,identity,expected_resource_manifest_sha256,generated,final_recheck)
    return {'code':'COMPLETE_CONFIG_GENERATED','exit_code':0,'identity':identity,'dataset':str(dataset_path.relative_to(root)),
            'checks':checks,'transaction':transaction,'product_build_adoption_performed':False}
