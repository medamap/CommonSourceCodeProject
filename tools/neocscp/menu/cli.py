"""Inventory, independent verification, frozen generation, gated product planning."""
import argparse,copy,json,os,subprocess
from pathlib import Path
from ..canonical import canonical,sha,unb64,strict_load,Refusal
from .inventory import ROOT,OUT,run,save,producer
from .model import select,apply_overlays,require,finalized_symbols
from .generate import render,verify_generated,promotion_gate
from .oracle import verify_rc,verify_android
from .transaction import publish,expected_tree_bytes,regular_tree
from .schema import validate_schema
from .inputs import FrozenInputs

def freeze_producer(frozen):
    initial=producer()
    for name in initial:frozen.read(name)
    hashes={p:frozen.hashes[p] for p in initial}
    require(hashes==initial,'STALE_PRODUCER','capture changed')
    frozen.producer_hashes=hashes
    return hashes

def bundle_name(directory,name):return (Path(directory)/name).absolute().relative_to(ROOT).as_posix()

def capture_bundle(directory=OUT,frozen=None):
    frozen=frozen or FrozenInputs(ROOT)
    if not hasattr(frozen,'producer_hashes'):freeze_producer(frozen)
    manifest_name=bundle_name(directory,'manifest.json');manifest=frozen.json(manifest_name)
    expected=dict(manifest['outputs']);expected['manifest.json']=frozen.hashes[manifest_name]
    payload=expected_tree_bytes(directory,expected)
    for name,raw in payload.items():
        key=bundle_name(directory,name)
        if key in frozen.data:require(frozen.data[key]==raw,'STALE_DATASET',name)
        frozen.data[key]=raw;frozen.hashes[key]=sha(raw)
    # Capture source/dependency bytes before any oracle consumes their content.
    for e in manifest['inputs']:frozen.read(os.fsdecode(unb64(e['path_bytes_base64'])))
    for p in manifest['dependencies']:frozen.read(p)
    for p in manifest['captured_input_digests']:frozen.read(p)
    return frozen,manifest

def verify(directory=OUT,frozen=None):
    frozen,manifest=capture_bundle(directory,frozen);counts={}
    read=lambda name:frozen.json(bundle_name(directory,name))
    docs=read('rc-ir.json');validate_schema('rc-ir',docs)
    require(frozen.producer_hashes==manifest['producer'],'STALE_PRODUCER','recursive menu producer dependencies')
    require(subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT).decode().strip()==manifest['source_commit'],'STALE_HEAD','source revision')
    for e in manifest['inputs']:
        p=os.fsdecode(unb64(e['path_bytes_base64']));require(frozen.hashes[p]==e['sha256'],'STALE_SOURCE',p)
    for p,h in manifest['dependencies'].items():require(frozen.hashes[p]==h,'STALE_DEPENDENCY',p)
    for p,h in manifest['captured_input_digests'].items():require(frozen.hashes[p]==h,'STALE_INPUT',p)
    for name,fn in [('rc-ir.json',verify_rc),('android-raw.json',verify_android)]:
        counts[name]=sum(fn(doc,frozen.read(os.fsdecode(unb64(doc['path_bytes_base64'])))) for doc in read(name))
    from .bindings import verify_literal_bindings
    counts['literal_bindings']=verify_literal_bindings(ROOT,read('machine-bindings.json'))
    frozen.check();require(producer()==frozen.producer_hashes,'STALE_PRODUCER','end verification')
    return counts

def project(doc,identity,profile=None,overlays=None,policy=None,mode='raw-review',producer_hashes=None,input_digests=None):
    initial=producer_hashes or producer()
    profile,overlays,policy=copy.deepcopy((profile,overlays,policy))
    require(set(identity)=={'platform','frontend','machine'} and identity['frontend'] in ('gui','headless'),'IDENTITY','explicit platform x frontend x machine')
    require(all(isinstance(v,str) and __import__('re').fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]*',v) for v in identity.values()),'IDENTITY','safe symbolic identity')
    if profile is not None:validate_schema('authoring-profile',profile)
    if overlays is not None:validate_schema('overlay',overlays)
    if profile is None:
        require(mode=='raw-review','AUTHORING_PROFILE_REQUIRED','closed authoring input required');nodes=doc['nodes'];menus=doc['menus']
    else:nodes,menus=select(doc,profile)
    selected_menus={m['id'] for m in menus}
    require(not any(d.get('menu_id') is None or d.get('menu_id') in selected_menus for d in doc['diagnostics']),'SOURCE_DIAGNOSTIC','selected menu syntax')
    if overlays:
        require(policy is not None and policy.get('definitions') is not None,'DEFINITIONS_REQUIRED','definition catalog')
        nodes,_=apply_overlays(nodes,[m['id'] for m in menus],overlays,policy['definitions'],identity)
    if mode=='product':
        # No recognized Q-MENU ruling exists; policy JSON cannot grant itself authority.
        promotion_gate(identity,profile,policy,overlays or [],nodes,ROOT)
    files=render(nodes,menus);count=verify_generated(files,nodes,menus)
    manifest={'schema_version':'menu-generation-v2','mode':mode,'identity':identity,'source_sha256':doc['source_sha256'],
              'source_blob_oid':doc['blob_oid'],'source_path_bytes_base64':doc['path_bytes_base64'],'authoring_profile_digest':sha(canonical(profile)),
              'authoring_macros':profile['macros'] if profile else None,'authoring_language_codepage_evidence':doc['environment'],'runtime_macro_profile_adopted':None,'overlay_digest':sha(canonical(overlays)), 'policy_digest':sha(canonical(policy)),
              'source_condition_ids_preserved':True,'nodes':count,'producer':initial,'captured_input_digests':input_digests or {},
              'outputs':{p:sha(v) for p,v in files.items()},'query_invoke':'unavailable; approved runtime bridge not implemented',
              'promotion':'review-only' if mode!='product' else 'requires operator review before build/runtime adoption'}
    require(producer()==initial,'STALE_PRODUCER','generation closure changed')
    files['menu-generation-manifest.json']=canonical(manifest);return files

def merge_expected(output,files,expected,mode):
    if expected is None:return files
    # Reject keys/node kinds/full tree before any target content read.
    existing=expected_tree_bytes(output,expected)
    require(not set(existing)&set(files),'EXISTING_MENU_OUTPUT','no silent overwrite')
    if mode=='product':require(set(expected)=={'src/config.h','src/config.cpp','src/res/resource.h','generation-manifest.json','resource-generation-manifest.json'},'EXACT_FIVE_EXISTING','preserve accepted config/resource tree')
    return {**existing,**files}

def generation_inputs(source,profile_path,overlays_path,policy_path,expected_path,directory):
    frozen=FrozenInputs(ROOT);freeze_producer(frozen)
    names=[p for p in (profile_path,overlays_path,policy_path,expected_path) if p]
    for p in names:frozen.read(Path(p).absolute().relative_to(ROOT).as_posix())
    capture_bundle(directory,frozen);verify(directory,frozen)
    return frozen

def generate_to(source,output,identity,profile_path=None,overlays_path=None,policy_path=None,expected_path=None,directory=OUT,mode='raw-review',after_render=None):
    frozen=generation_inputs(source,profile_path,overlays_path,policy_path,expected_path,directory)
    get=lambda p:frozen.json(Path(p).absolute().relative_to(ROOT).as_posix()) if p else None
    docs=frozen.json(bundle_name(directory,'rc-ir.json'));matches=[d for d in docs if os.fsdecode(unb64(d['path_bytes_base64']))==source]
    require(len(matches)==1,'SOURCE_SELECTION',source);doc=matches[0]
    require(frozen.hashes[source]==doc['source_sha256'],'STALE_SOURCE',source)
    files=project(doc,identity,get(profile_path),get(overlays_path),get(policy_path),mode,frozen.producer_hashes,dict(frozen.hashes))
    if after_render:after_render()
    files=merge_expected(output,files,get(expected_path),mode)
    def recheck():
        frozen.check();require(producer()==frozen.producer_hashes,'STALE_PRODUCER','publication closure changed')
    recheck();return publish(output,files,get(expected_path),frozen.hashes,ROOT,before_recheck=recheck)

def actual_checks(directory=OUT,result_directory=None):
    frozen=FrozenInputs(ROOT);freeze_producer(frozen);capture_bundle(directory,frozen)
    result=verify(directory,frozen);docs=frozen.json(bundle_name(directory,'rc-ir.json'));rows=[];payload={}
    destination=ROOT/'persistent_datas/menu/review/all-branches-v6'/sha(canonical(frozen.producer_hashes))
    for doc in docs:
        files=project(doc,{'platform':'source','frontend':'gui','machine':'all-branches-review'},producer_hashes=frozen.producer_hashes,input_digests=dict(frozen.hashes))
        prefix=sha(unb64(doc['path_bytes_base64']));hashes={p:sha(b) for p,b in files.items()}
        for name,raw in files.items():payload[prefix+'/'+name]=raw
        rows.append({'output_directory':(destination/prefix).relative_to(ROOT).as_posix(),'saved_files':hashes,'source_blob_oid':doc['blob_oid'],'source_path_bytes_base64':doc['path_bytes_base64'],'source_sha256':doc['source_sha256'],'nodes':len(doc['nodes']),
                     'cpp_sha256':hashes['src/menu.cpp'],'header_sha256':hashes['src/menu.h'], 'manifest_sha256':hashes['menu-generation-manifest.json']})
    hashes={p:sha(raw) for p,raw in payload.items()}
    def recheck():
        frozen.check();require(producer()==frozen.producer_hashes,'STALE_PRODUCER','review publication')
    if destination.exists():require(regular_tree(destination)==hashes,'STALE_REVIEW_OUTPUT','preserve previous review artifacts')
    else:publish(destination,payload,None,frozen.hashes,ROOT,before_recheck=recheck)
    recheck();saved=expected_tree_bytes(destination,hashes)
    for doc,row in zip(docs,rows):
        prefix=sha(unb64(doc['path_bytes_base64']))
        verify_generated({name:saved[prefix+'/'+name] for name in row['saved_files']},doc['nodes'],doc['menus'])
    save((Path(result_directory) if result_directory else ROOT/'datastore/m4/TEM-0027')/'actual-generation-checks.json',{'mode':'raw-review-all-branches; no product policy','inventory_directory':Path(directory).absolute().relative_to(ROOT).as_posix(),'checks':rows,'independent_input_checks':result,'total_generated_nodes':sum(r['nodes'] for r in rows)})
    return {'sources':len(rows),'total_generated_nodes':sum(r['nodes'] for r in rows),'independent_checks':result}

def main():
    ap=argparse.ArgumentParser();ap.add_argument('action',choices=['inventory','verify','actual-checks','generate']);ap.add_argument('--inventory-directory',default=str(OUT));ap.add_argument('--result-directory');ap.add_argument('--source');ap.add_argument('--output');ap.add_argument('--platform');ap.add_argument('--frontend');ap.add_argument('--machine');ap.add_argument('--profile');ap.add_argument('--overlays');ap.add_argument('--policy');ap.add_argument('--mode',choices=['raw-review','selected-review','product'],default='raw-review');ap.add_argument('--expected-tree');a=ap.parse_args()
    try:
        if a.action=='inventory':
            frozen=FrozenInputs(ROOT);expected=frozen.json(Path(a.expected_tree).absolute().relative_to(ROOT).as_posix()) if a.expected_tree else None
            r=run(a.inventory_directory,expected,before_publish=frozen.check)
        elif a.action=='verify':r=verify(a.inventory_directory)
        elif a.action=='actual-checks':r=actual_checks(a.inventory_directory,a.result_directory)
        else:
            require(all((a.source,a.output,a.platform,a.frontend,a.machine)),'EXPLICIT_INPUT','source/output/platform/frontend/machine')
            if a.mode!='product':
                from .inputs import relative_key
                relative_key(Path(a.output).absolute().relative_to(ROOT).as_posix())
                require(Path(a.output).absolute().is_relative_to(ROOT/'persistent_datas/menu/review'),'REVIEW_DESTINATION','review outputs must stay in persistent_datas/menu/review')
            r=generate_to(a.source,a.output,dict(platform=a.platform,frontend=a.frontend,machine=a.machine),a.profile,a.overlays,a.policy,a.expected_tree,a.inventory_directory,a.mode)
        print(json.dumps(r,ensure_ascii=False,indent=2))
    except Refusal as e:print(json.dumps({'refusal':e.code,'detail':e.detail},ensure_ascii=False));raise SystemExit(e.exit_code)
if __name__=='__main__':main()
