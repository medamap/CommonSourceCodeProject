"""Tracked authority inventory and literal M2/M4 binding reconciliation."""
import json,os,re,subprocess
from pathlib import Path
from collections import Counter
from ..canonical import b64,unb64,sha,canonical,identity,Refusal
from .parser import parse_rc,evidence
from .lexer import lex

ROOT=Path(__file__).resolve().parents[3]
OUT=ROOT/'persistent_datas/menu/inventory-v2'

DEPENDENCIES=['persistent_datas/foundation/TEM-0049/manifest.json','persistent_datas/foundation/TEM-0049/syntax.json','datastore/m2/TEM-0011/windows-references.json','datastore/m2/TEM-0011/inventory.json','datastore/m2/TEM-0011/android-associations.json','datastore/m2/TEM-0010/design.md','datastore/m2/TEM-0012/selectors.json','datastore/m2/TEM-0012/windows.json','datastore/m2/TEM-0012/android.json','datastore/m2/TEM-0012/configurations.json','datastore/m4/TEM-0053/counts.json','datastore/m4/TEM-0053/group-requirements.json','datastore/m4/TEM-0053/escalation.md','persistent/resource-labels/labels.json','persistent/resource-labels/finalized/catalog.json']

def load(p): return json.loads((ROOT/p).read_bytes())
def save(p,v): p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(canonical(v))

def android(path,data,oid):
    tokens=[t for t in lex(data) if t.kind not in ('comment','newline')];calls=[]
    for i,t in enumerate(tokens):
        if t.raw!=b'addNode' or i+1>=len(tokens) or tokens[i+1].raw!=b'(':continue
        depth=0;args=[];start=i+2;k=start
        for j in range(i+1,len(tokens)):
            r=tokens[j].raw
            if r==b'(':depth+=1
            elif r==b')':
                depth-=1
                if depth==0:
                    args.append(b64(data[tokens[k].start:tokens[j].start].strip()));break
            elif r==b',' and depth==1:
                args.append(b64(data[tokens[k].start:tokens[j].start].strip()));k=j+1
        else: raise Refusal('ANDROID_CALL','unclosed addNode')
        calls.append({'id':identity('android-addNode',[b64(path),t.start,'android-addNode',t.start]),'arguments_bytes_base64':args,
                      'evidence':evidence(path,data,t.start,tokens[j].end,oid),
                      'adoption':'raw-candidate-only; loops/dispatch/query semantics not approved'})
    return {'path_bytes_base64':b64(path),'source_sha256':sha(data),'blob_oid':oid,'raw_bytes_base64':b64(data),'calls':calls,'adoption':'pending-Q-MENU-01'}

def assemble(frozen):
    manifest=frozen.json('persistent_datas/foundation/TEM-0049/manifest.json')
    entries={unb64(e['path_bytes_base64']):e for e in manifest['entries'] if e['kind']=='blob' and e['mode'] in ('100644','100755')}
    tracked=frozen.tracked.split(b'\0');rc=sorted(p for p in tracked if p.endswith(b'.rc'))
    ap=sorted(p for p in tracked if p.startswith(b'src/Android/menu/') and p.endswith(b'.cpp'))
    source_inputs=[];docs=[];ads=[];includes=[]
    for p in rc+ap:
        e=entries[p];data=frozen.read(os.fsdecode(p))
        if sha(data)!=e['sha256']:raise Refusal('STALE_SOURCE',os.fsdecode(p))
        source_inputs.append({k:e[k] for k in ('path_bytes_base64','blob_oid','sha256','byte_size')})
        if p in rc: docs.append(parse_rc(p,data,e['blob_oid']))
        elif b'Menu::Menu(' in data:ads.append(android(p,data,e['blob_oid']))
    for d in docs:
        path=unb64(d['path_bytes_base64'])
        for env in d['environment']:
            if env['kind']!='include':continue
            value=unb64(env['expression_bytes_base64']);m=re.fullmatch(rb'"([^"\n]+)"',value)
            target=path.rsplit(b'/',1)[0]+b'/'+m[1] if m else None
            resolved=target in entries if target else False
            includes.append({'source_path_bytes_base64':d['path_bytes_base64'],'target_path_bytes_base64':b64(target) if target else None,'resolution':'resolved_local' if resolved else 'external_authoring_provider_unresolved','target_sha256':entries[target]['sha256'] if resolved else None,'condition_ids':env['condition_ids'],'evidence':env['evidence'],'diagnostic':None if resolved else 'RC authoring SDK include environment is not supplied; raw ASCII facts remain usable; macro-dependent product selection requires explicit provider evidence'})
    # Accepted raw foundation: literal references only, never basename->selector inference.
    syntax=frozen.json('persistent_datas/foundation/TEM-0049/syntax.json')
    records=syntax['records'] if isinstance(syntax,dict) else syntax
    edges=[r for r in records if r.get('target_path_bytes_base64') and
           (unb64(r['target_path_bytes_base64']).endswith(b'.rc') or b'/menu/' in unb64(r['target_path_bytes_base64']))]
    from .bindings import derive
    m2=frozen.json('datastore/m2/TEM-0011/android-associations.json')
    bindings,deltas=derive(records,docs,ads,frozen.json('datastore/m2/TEM-0012/android.json'))
    # Bindings carry source IDs; all actual provider bytes are explicit inputs.
    providers={unb64(r['evidence']['path_bytes_base64']) for r in records if r['kind'] in ('xml-text','cmake-command','cmake-argument','gradle-block','include') and (unb64(r['evidence']['path_bytes_base64']).startswith((b'vc++2017/',b'androidstudio/')) or unb64(r['evidence']['path_bytes_base64'])==b'src/vm/vm.h')}
    for p in sorted(providers):
        e=entries[p]
        if sha(frozen.read(os.fsdecode(p)))!=e['sha256']:raise Refusal('STALE_BINDING_SOURCE',os.fsdecode(p))
        source_inputs.append({k:e[k] for k in ('path_bytes_base64','blob_oid','sha256','byte_size')})
    p=b'src/res/resource.h';e=entries[p]
    if sha(frozen.read(os.fsdecode(p)))!=e['sha256']:raise Refusal('STALE_SOURCE','resource.h')
    source_inputs.append({k:e[k] for k in ('path_bytes_base64','blob_oid','sha256','byte_size')})
    missing=[{'variant':a['variant'],'literal':r['literal'],'target':r['target']} for a in m2 for r in a['fragment_menu_references'] if not r['exists_in_tree']]
    referenced={unb64(r['target_path_bytes_base64']) for r in edges}
    rcusage=Counter(unb64(r['target_path_bytes_base64']) for r in edges if r['kind'].startswith('xml-reference'))
    summary={'tracked_rc':len(rc),'rc_with_menu':sum(bool(d['menus']) for d in docs),'rc_menus':sum(len(d['menus']) for d in docs),
             'rc_nodes':sum(len(d['nodes']) for d in docs),'rc_commands':sum(n['kind']=='command' for d in docs for n in d['nodes']),
             'android_cpp':len(ap),'android_constructors':len(ads),'android_addNode_calls':sum(len(a['calls']) for a in ads),
             'literal_machine_rc_bindings':len(bindings),'raw_android_rc_candidate_deltas':len(deltas),
             'external_authoring_include_diagnostics':sum(i['resolution']!='resolved_local' for i in includes),
             'rc_diagnostics':sum(len(d['diagnostics']) for d in docs),'non_ascii_labels':sum(n['label_bytes_base64'] is not None and n['label_utf8'] is None for d in docs for n in d['nodes']),
             'm2_missing_menu_references':missing,'orphan_rc':[os.fsdecode(p) for p in rc if p not in referenced],
             'orphan_android':[os.fsdecode(unb64(a['path_bytes_base64'])) for a in ads if unb64(a['path_bytes_base64']) not in referenced],
             'shared_rc_reference_occurrences':{os.fsdecode(p):n for p,n in rcusage.items() if n>1},
             'search_commands':[['git','ls-files','-z'],['git','grep','-l','-E','^[[:space:]]*[A-Za-z0-9_]+[[:space:]]+MENU(EX)?','--','*.rc'],['git','grep','-l','-F','Menu::Menu(','--','src/Android/menu/*.cpp']]}
    outputs={name:canonical(value) for name,value in [('rc-ir.json',docs),('android-raw.json',ads),('literal-bindings.json',edges),('summary.json',summary),('machine-bindings.json',bindings),('authoring-include-diagnostics.json',includes),('android-candidate-deltas.json',deltas)]}
    outputs['manifest.json']=canonical({'schema_version':'menu-inventory-v2','status':'raw-inventory; no effective approved product','source_commit':manifest['source_commit'],'source_tree':manifest['source_tree'],'inputs':source_inputs,'dependencies':{p:frozen.hashes[p] for p in DEPENDENCIES},'producer':frozen.producer_hashes,'captured_input_digests':dict(frozen.hashes),'outputs':{p:sha(raw) for p,raw in outputs.items()},'foundation_status':'inventory_partial/not_promotable retained'})
    return outputs

def capture_inputs():
    from .inputs import FrozenInputs
    frozen=FrozenInputs(ROOT)
    initial=producer()
    for name in initial:frozen.read(name)
    frozen.producer_hashes={p:frozen.hashes[p] for p in initial}
    if frozen.producer_hashes!=initial:raise Refusal('STALE_PRODUCER','capture changed')
    for name in DEPENDENCIES:frozen.read(name)
    frozen.tracked=subprocess.check_output(['git','ls-files','-z'],cwd=ROOT)
    manifest=frozen.json('persistent_datas/foundation/TEM-0049/manifest.json')
    frozen.source_commit=manifest['source_commit']
    # Freeze every possible literal binding provider before parsing any menu.
    entries={unb64(e['path_bytes_base64']):e for e in manifest['entries'] if e['kind']=='blob' and e['mode'] in ('100644','100755')}
    for path,e in entries.items():
        if path.endswith(b'.rc') or path.startswith(b'src/Android/menu/') or path.startswith(b'vc++2017/') and path.endswith(b'.vcxproj') or path.startswith(b'androidstudio/') and path.endswith((b'.txt',b'.gradle',b'.gradle.kts')) or path in (b'src/vm/vm.h',b'src/res/resource.h'):
            data=frozen.read(os.fsdecode(path))
            if sha(data)!=e['sha256']:raise Refusal('STALE_SOURCE',os.fsdecode(path))
    return frozen

def validate_bundle(outputs,frozen):
    from ..canonical import strict_load
    from .schema import validate_schema
    from .oracle import verify_rc,verify_android
    from .bindings import verify_literal_bindings
    parsed={p:strict_load(raw) for p,raw in outputs.items()}
    validate_schema('rc-ir',parsed['rc-ir.json'])
    for name,oracle in [('rc-ir.json',verify_rc),('android-raw.json',verify_android)]:
        for doc in parsed[name]:oracle(doc,frozen.read(os.fsdecode(unb64(doc['path_bytes_base64']))))
    verify_literal_bindings(ROOT,parsed['machine-bindings.json'])
    m=parsed['manifest.json']
    if m['captured_input_digests']!=frozen.hashes:raise Refusal('INVENTORY_INPUT_BINDING','captured first-read hashes')
    if set(outputs)!=set(m['outputs'])|{'manifest.json'} or any(sha(outputs[p])!=h for p,h in m['outputs'].items()):raise Refusal('INVENTORY_OUTPUT_SET','exact assembled payload')

def run(output=None,expected=None,before_publish=None):
    """Immutable new bundle by default; updates require an explicit expected tree."""
    from .transaction import publish
    frozen=capture_inputs()
    outputs=assemble(frozen)
    validate_bundle(outputs,frozen)
    def recheck():
        if before_publish:before_publish()
        frozen.check()
        if producer()!=frozen.producer_hashes:raise Refusal('STALE_PRODUCER','recursive producer closure changed')
        if subprocess.check_output(['git','ls-files','-z'],cwd=ROOT)!=frozen.tracked:raise Refusal('STALE_DISCOVERY','tracked path set')
        if subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT).decode().strip()!=frozen.source_commit:raise Refusal('STALE_HEAD','source commit')
    recheck()
    publish(output or OUT,outputs,expected,frozen.hashes,ROOT,before_recheck=recheck)
    from ..canonical import strict_load
    return strict_load(outputs['summary.json'])

def producer():
    from .inputs import safe_bytes
    own=Path(__file__).parent
    paths=list(own.rglob('*.py'))+list(own.rglob('*.json'))+[own/'README.md',own/'requirements.txt',own.parent/'canonical.py',own.parent/'__init__.py']
    return {p.relative_to(ROOT).as_posix():sha(safe_bytes(p)) for p in sorted(paths) if p.is_file() and '__pycache__' not in p.parts}
if __name__=='__main__':print(json.dumps(run(),ensure_ascii=False,indent=2))
