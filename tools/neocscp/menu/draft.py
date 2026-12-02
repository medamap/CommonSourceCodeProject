"""Android-based evidence proposal. No proposal record can authorize a product publish."""
import json,re,ast,os,copy
from pathlib import Path
from collections import Counter,defaultdict
from ..canonical import canonical,sha,b64,unb64,strict_load
from .inventory import ROOT,producer
from .inputs import FrozenInputs
from .cli import freeze_producer
from .android_draft import constructor
from .handler_draft import extract
from .transaction import publish,regular_tree,expected_tree_bytes
from .model import require
from .schema import validate_schema
from .final_facts import DECISIONS,Q2

RULING='datastore/m4/TEM-0027/adjudication-Q-MENU-01-ruling-20261123.md'
RAW='persistent_datas/menu/inventory-v3/'
MACHINE_GUARDS={'USE_BOOT_MODE','USE_CPU_TYPE','USE_SPECIAL_RESET','USE_DIPSWITCH','USE_OPTION_SWITCH','USE_DEVICE_TYPE','USE_DRIVE_TYPE','USE_KEYBOARD_TYPE','USE_MOUSE_TYPE','USE_JOYSTICK_TYPE','USE_SOUND_TYPE','USE_MONITOR_TYPE','USE_PRINTER_TYPE','USE_SERIAL_TYPE','USE_FLOPPY_DISK','USE_QUICK_DISK','USE_HARD_DISK','USE_TAPE','USE_CART','USE_COMPACT_DISC','USE_LASER_DISC','USE_BUBBLE','USE_BINARY_FILE'}
PF_GUARDS={'USE_D3D9','USE_DDRAW','USE_DSHOW','USE_VIDEO_CAPTURE','USE_DIRECTSHOW','USE_DIRECTDRAW'}
PF_FEATURES=re.compile(r'\b(?:Dwm\w*|DirectDraw\w*|DirectShow\w*|ANativeWindow\w*|egl\w*|JNIEnv|Vulkan\w*)\b|config\.(?:use_d3d9|use_direct2d1|use_direct3d9|use_opengl|use_opengles\w*)')

class Symbols:
    def __init__(self,labels):
        self.values={};self.ids={}
        for label in labels['labels']:
            nums={d['integer_decimal'] for d in label['definitions']}
            if len(nums)==1 and None not in nums:self.values[label['symbol']]=int(next(iter(nums)))
            self.ids[label['symbol']]=[d['id'] for d in label['definitions']]
    def canonical(self,expr):
        expr=re.sub(r'\s+','',expr)
        if re.fullmatch(r'ID_\w+',expr):return expr
        m=re.fullmatch(r'(ID_\w+)\+(\d+)',expr)
        if m:
            base,offset=m[1],int(m[2])
            if offset==0:return base
            q=re.fullmatch(r'(.*?)(\d+)',base)
            if q:
                name=q[1]+str(int(q[2])+offset)
                if base in self.values and name in self.values and self.values[name]-self.values[base]==offset:return name
        return expr
    def target_relation(self,key,expression,contexts):
        if self.canonical(expression)==key:return 'exact-symbol-or-proven-source-series'
        match=re.match(r'^\s*(ID_\w*0)\s*\+',expression)
        if not match or not re.fullmatch(r'ID_\w+',key):return None
        base=match[1];q=re.fullmatch(r'(.*?)(\d+)',base);k=re.fullmatch(re.escape(q[1])+r'(\d+)',key)
        if not k or base not in self.values or key not in self.values:return None
        delta=int(k[1]);
        if self.values[key]-self.values[base]!=delta:return None
        bound=None
        for c in contexts:
            text=unb64(c['expression_bytes_base64']).decode('utf-8','replace');m=re.search(r'for\s*\(\s*int\s+\w+\s*=\s*0\s*;\s*\w+\s*<\s*(\d+)',text)
            if m:bound=int(m[1])
        return 'proven-literal-query-loop' if bound is not None and delta<bound else 'conditional-symbolic-family; runtime upper bound unresolved' if bound is None else None

def query_effect(q):
    a=q['arguments'];method='->' in q['callee'] or '.' in q['callee'];offset=0 if method else 1;op=q['operation'];e={}
    if op=='SetMenuItemInfo' and not method and len(a)>=4:e={'target_expression':a[1],'state_expression':a[3],'by_position_expression':a[2],'property':'MENUITEMINFO object; caption buffer/source mutations retained in function body'}
    elif op=='CheckMenuRadioItem' and len(a)>=offset+3:e={'target_first':a[offset],'target_last':a[offset+1],'selected_expression':a[offset+2],'checked_semantics':'source inclusive range equality; legacy numeric policy only'}
    elif op in ('CheckMenuItem','EnableMenuItem','SetMenuItemInfo','SetMenuItemThumbnail') and len(a)>offset+1:e={'target_expression':a[offset],'state_expression':a[offset+1],'property':{'CheckMenuItem':'checked','EnableMenuItem':'enabled','SetMenuItemInfo':'caption-buffer','SetMenuItemThumbnail':'thumbnail-buffer'}[op]}
    elif op=='AppendMenu' and len(a)>2:e={'target_expression':a[2],'dynamic_menu_operation':'append','source_arguments':a}
    elif op=='InsertMenu' and len(a)>3:e={'target_expression':a[3],'dynamic_menu_operation':'insert','source_arguments':a}
    elif op in ('DeleteMenu','RemoveMenu') and len(a)>1:e={'target_expression':a[1],'dynamic_menu_operation':'legacy-source-remove','source_arguments':a}
    else:e={'unresolved_reason':'unrecognized source API arity','source_arguments':a}
    return e

def command_ledger(android,rcs,handlers,symbols,common_authority=None):
    common_authority=common_authority or {}
    keys=sorted({symbols.canonical(n['command_expression']) for d in android for n in d['instances'] if n['kind']=='command'}|{n['command_key'] for d in rcs for n in d['nodes'] if n['kind']=='command'})
    invokes=defaultdict(list);queries=defaultdict(list);cond={c['id']:c for h in handlers for c in h['conditions']}
    groupindex={g['id']:g for h in handlers for g in h['invoke_groups']};queryindex={q['id']:q for h in handlers for q in h['query_operations']}
    for h in handlers:
        for g in h['invoke_groups']:
            for ordinal,label in enumerate(g['labels']):
                if label['expression'].startswith('ID_'):
                    invokes[symbols.canonical(label['expression'])].append({'group_id':g['id'],'alias_ordinal':ordinal,'platform':h['platform'],'source_expression':label['expression'],'condition_ids':label['condition_ids']+g.get('condition_ids',[])})
        for q in h['query_operations']:
            effect=query_effect(q);q['effect']=effect;targets=[effect.get(x) for x in ('target_expression','target_first','target_last','selected_expression') if effect.get(x)]
            for key in keys:
                relations=[symbols.target_relation(key,t,q['runtime_contexts']) for t in targets]
                # Radio endpoints in one verified source numeric-suffix series.
                if effect.get('target_first') and effect.get('target_last'):
                    first,last=symbols.canonical(effect['target_first']),symbols.canonical(effect['target_last']);f=re.fullmatch(r'(.*?)(\d+)',first);l=re.fullmatch(r'(.*?)(\d+)',last);k=re.fullmatch(r'(.*?)(\d+)',key)
                    if f and l and k and f[1]==l[1]==k[1] and all(n in symbols.values for n in (first,last,key)) and symbols.values[first]<=symbols.values[key]<=symbols.values[last]:relations.append('explicit legacy source suffix range; not Neo range approval')
                if any(relations):queries[key].append({'operation_id':q['id'],'platform':h['platform'],'relations':sorted(set(r for r in relations if r))})
    rows=[]
    for key in keys:
        iv=invokes.get(key,[]);qr=queries.get(key,[]);guardnames=set();evidence_refs=[];config=set();calls=set();platforms={x['platform'] for x in iv};bodytext=''
        for ref in iv:
            g=groupindex[ref['group_id']];evidence_refs.append(g['id']);bodytext+=unb64(g['body_bytes_base64']).decode('utf-8','replace')+'\n'
            for c in ref['condition_ids']:
                if c in cond:
                    from .lexer import lex
                    guardnames.update(t.raw.decode() for t in lex(unb64(cond[c]['expression_bytes_base64'])) if t.kind=='word' and t.raw.startswith(b'USE_'))
            config.update(c['field'] for c in g['features']['config_references']);calls.update(c['callee'] for c in g['features']['calls'])
        hardware=sorted(guardnames&MACHINE_GUARDS);pf=sorted(guardnames&PF_GUARDS);reason=None
        if re.fullmatch(r'ID_OPEN_DEBUGGER[0-7]',key) and iv and any(n['kind']=='command' and n['command_key']==key for d in rcs for n in d['nodes']):category='machine-specific';rule='M-DEBUGGER-RC';basis='machine RC CPU debugger occurrence plus handler index arithmetic and VM-sensitive availability; latest single-control-plane decision applies'
        elif hardware:category='machine-specific';rule='M-CAPABILITY-GUARD';basis='source handler guarded by VM/media capability '+','.join(hardware)
        elif pf or PF_FEATURES.search(' '.join(calls)+' '+' '.join('config.'+x for x in config)):category='platform-specific';rule='P-BACKEND-FEATURE';basis='observed backend/API/config dependency, not the example feature list'
        elif key in common_authority:category='common';rule=common_authority[key]['rule'];basis='explicit Q1/Q2 common-feature ruling with pinned source definitions; Q-CONFIG ownership unresolved';evidence_refs+=common_authority[key]['definition_ids']
        elif platforms=={'android','win32'} and (config or calls):category='common';rule='C-PORTABLE-DISPATCH-BOTH';basis='same symbolic source command has actual actions on both frontends; platform behaviors remain separate'
        else:category='unclassified';rule='U-EVIDENCE-INCOMPLETE';reason='no source invoke match' if not iv else 'source effects/platform boundary insufficient for a confident category';basis=reason
        rows.append({'command_key':key,'source_definition_ids':symbols.ids.get(key,[]),'rc_occurrence_refs':[n['id'] for d in rcs for n in d['nodes'] if n['kind']=='command' and n['command_key']==key],'category':category,'classification_rule':rule,'classification_basis':basis,'unclassified_reason':reason,'classification_evidence_refs':evidence_refs,'hardware_guard_symbols':hardware,'platform_guard_symbols':pf,'config_fields':sorted(config),'source_calls':sorted(calls),'invoke_refs':iv,'query_refs':qr,'query_unresolved_reason':None if qr else 'no exact/proven-family query correspondence; dynamic/parameter/other query behavior not inferred','invoke_unresolved_reason':('; '.join(sorted({groupindex[r['group_id']]['invoke_chain']['unresolved_reason'] for r in iv if groupindex[r['group_id']]['invoke_chain']['unresolved_reason']})) or None) if iv else 'no actual case or bound macro case for this expression','status':'derived-review-proposal','runtime_validated':False,'dispatch_differences':'preserved per platform/group/guard; no numeric alias merge'})
    functions=defaultdict(list)
    for h in handlers:
        for fn in h['function_records']:functions[(h['platform'],fn['name'])].append(fn)
    for row in rows:
        row['helper_function_refs']=[{'platform':ref['platform'],'function_id':fn['id'],'call_evidence':call['evidence'],'binding_status':'source name/arity candidate; overload/guard resolution retained'} for ref in row['invoke_refs'] for call in groupindex[ref['group_id']]['features']['calls'] for fn in functions.get((ref['platform'],call['callee']),[]) if len(fn['parameters'])==len(call['arguments'])]
    return rows

def classify_nodes(android,ledger,symbols):
    lookup={r['command_key']:r for r in ledger}
    for d in android:
        templates={n['id']:n for n in d['templates']};nodes=d['instances'];byid={n['id']:n for n in nodes}
        for n in nodes:
            t=templates[n['template_id']]
            if n['kind']=='command':
                key=symbols.canonical(n['command_expression']);entry=lookup[key];n['canonical_command_key']=key;n['category']=entry['category'];n['category_evidence_refs']=entry['classification_evidence_refs']+[t['id']];n['unclassified_reason']=entry['unclassified_reason'];n['classification_rule']=entry['classification_rule']
            elif n['parent_id']=='external-root':n['category']='common';n['classification_rule']='C-BASEMENU-ROOT-CONTAINER';n['category_evidence_refs']=[t['id']];n['unclassified_reason']=None
        for n in reversed(nodes):
            if n['category'] is not None:continue
            children=[c for c in nodes if c['parent_id']==n['id']];cats={c['category'] for c in children}
            if len(cats)==1 and 'unclassified' not in cats and None not in cats:n['category']=next(iter(cats));n['classification_rule']='GROUP-UNIFORM-CHILDREN';n['unclassified_reason']=None
            else:n['category']='unclassified';n['classification_rule']='U-MIXED-OR-EMPTY-CONTAINER';n['unclassified_reason']='mixed, empty, or unresolved descendant category; grouping alone does not prove a semantic category'
            n['category_evidence_refs']=[c['id'] for c in children]+[n['template_id']]
        for n in nodes:n['proposal_disposition']='retain-for-independent-review'

def rc_differences(android,rcs,bindings,symbols):
    ad={d['path_bytes_base64']:d for d in android};rc={d['path_bytes_base64']:d for d in rcs};rows=[];bound=set()
    for b in bindings:
        for ap in b['android_paths_bytes_base64']:
            if ap not in ad:continue
            key=(ap,b['rc_path_bytes_base64'],b['selector'],b['machine_build_id'])
            if key in bound:continue
            bound.add(key);a=ad[ap];r=rc[b['rc_path_bytes_base64']];commands=defaultdict(list)
            for n in a['instances']:
                if n['kind']=='command':commands[symbols.canonical(n['command_expression'])].append(n['id'])
            for n in r['nodes']:
                matches=commands.get(n['command_key'],[]) if n['kind']=='command' else []
                status='retained-command-candidate' if matches else 'proposed-exclusion-independent-review' if n['kind']=='separator' or n['kind']=='command' else 'unclassified-container-correspondence'
                reason='same symbolic source command; duplicate/parent/label/order differences are NOT merged' if matches else 'Android Category/Property API contains no separator node; explicit RC exclusion proposal' if n['kind']=='separator' else 'no command in this literal Android baseline; source guard/feature mismatch remains for independent review' if n['kind']=='command' else 'container needs structural correspondence review; not silently deleted'
                rows.append({'machine_build_id':b['machine_build_id'],'selector':b['selector'],'android_path_bytes_base64':ap,'rc_path_bytes_base64':b['rc_path_bytes_base64'],'rc_node_id':n['id'],'rc_kind':n['kind'],'rc_evidence':n['evidence'],'android_candidates':matches,'disposition':status,'reason':reason,'independent_review':'pending-operator','boss_approved':False})
    mapped={b['rc_path_bytes_base64'] for b in bindings if b['android_paths_bytes_base64']}
    for d in rcs:
        if d['path_bytes_base64'] not in mapped:
            for n in d['nodes']:rows.append({'machine_build_id':None,'selector':None,'android_path_bytes_base64':None,'rc_path_bytes_base64':d['path_bytes_base64'],'rc_node_id':n['id'],'rc_kind':n['kind'],'rc_evidence':n['evidence'],'android_candidates':[],'disposition':'unclassified-no-Android-literal-binding','reason':'no candidate binding to an existing Android constructor; RC occurrence retained','independent_review':'pending-operator','boss_approved':False})
    return rows

def build(output,stage):
    f=FrozenInputs(ROOT);freeze_producer(f)
    deps=[RULING,'datastore/m4/TEM-0027/OPERATOR-Q-MENU-RULING-IMPLEMENT.md',RAW+'rc-ir.json',RAW+'android-raw.json',RAW+'machine-bindings.json',RAW+'android-candidate-deltas.json','persistent/resource-labels/labels.json','src/Android/menu/BaseMenu.h','src/Android/menu/BaseMenu.cpp','src/res/resource.h','src/win32/osd.h','src/win32/winmain.cpp','src/Android/android_main.cpp','persistent_datas/foundation/TEM-0049/manifest.json','datastore/m4/TEM-0053/group-requirements.json','datastore/m4/TEM-0053/counts.json']
    deps+=DECISIONS+['src/debugger.cpp','src/vm/debugger.h','src/Android/osd_console.cpp','src/win32/osd_console.cpp']
    for p in deps:f.read(p)
    manifest=f.json('persistent_datas/foundation/TEM-0049/manifest.json');entries={e['display_path']:e for e in manifest['entries'] if e['kind']=='blob'}
    rawandroid=f.json(RAW+'android-raw.json')
    for d in rawandroid:f.read(unb64(d['path_bytes_base64']).decode())
    for d in f.json(RAW+'rc-ir.json'):f.read(unb64(d['path_bytes_base64']).decode())
    for b in f.json(RAW+'machine-bindings.json'):
        for hp in b['vm_headers']:
            if hp:f.read(unb64(hp).decode())
    for path,raw in f.data.items():
        if path.startswith('src/') and path in entries:require(sha(raw)==entries[path]['sha256'],'STALE_TRACKED_SOURCE',path)
    android=[constructor(unb64(d['path_bytes_base64']),f.read(unb64(d['path_bytes_base64']).decode()),d['blob_oid']) for d in rawandroid]
    handlers=[extract(p.encode(),f.read(p),entries[p]['blob_oid']) for p in ('src/win32/winmain.cpp','src/Android/android_main.cpp')]
    labels=f.json('persistent/resource-labels/labels.json');common_authority={}
    for label in labels['labels']:
        defs=[d for d in label['definitions'] if 741<=d['evidence']['line_start']<=814]
        if defs or label['symbol'] in {'ID_FILTER_NONE','ID_FILTER_BLUR','ID_FILTER_RGB','ID_FILTER_GREEN','ID_FILTER_RF','ID_FILTER_DOT','ID_FILTER_SUPERIMPOSE'}:common_authority[label['symbol']]={'rule':'C-Q2-MEDAMAP64' if defs else 'C-Q1-FILTER','authority':Q2,'definition_ids':[d['id'] for d in (defs or label['definitions'])]}
    symbols=Symbols(labels);rcs=f.json(RAW+'rc-ir.json');bindings=f.json(RAW+'machine-bindings.json');ledger=command_ledger(android,rcs,handlers,symbols,common_authority);classify_nodes(android,ledger,symbols);diff=rc_differences(android,rcs,bindings,symbols)
    preview=[d for d in android if unb64(d['path_bytes_base64'])==b'src/Android/menu/x1turbo.cpp'];require(len(preview)==1,'FIRST_TARGET_SOURCE','explicit literal source')
    from .cpp_facts import pp_facts
    from .parser import evidence
    base_source=f.read('src/Android/menu/BaseMenu.h');base_entry=entries['src/Android/menu/BaseMenu.h'];initial_match=list(re.finditer(rb'checked\(false\), enabled\(true\)',base_source))[-1];require(initial_match is not None,'BASEMENU_INITIAL_STATE','actual source defaults')
    base_semantics={'initial_checked':False,'initial_enabled':True,'scope':'Android MenuNode construction only; NOT a runtime query guarantee','evidence':evidence(b'src/Android/menu/BaseMenu.h',base_source,initial_match.start(),initial_match.end(),base_entry['blob_oid'])}
    backend_raw=f.read('src/win32/osd.h');backend_entry=entries['src/win32/osd.h'];backend_sources=[]
    for header,field in [('d2d1','use_d2d1'),('d3d9','use_d3d9')]:
        refs=[evidence(b'src/win32/osd.h',backend_raw,m.start(),m.end(),backend_entry['blob_oid']) for m in re.finditer(rb'^[^\r\n]*(?:'+header.encode()+rb'\.h|'+header.encode()+rb'\.lib)[^\r\n]*',backend_raw,re.M)]
        require(refs,'BACKEND_PROVIDER_EVIDENCE',header);backend_sources.append({'id':'windows-backend:'+header,'config_field':field,'source_refs':refs,'scope':'observed Windows SDK dependency; no wasm backend implementation inferred'})
    capabilities=[]
    for hp in sorted({hp for b in bindings for hp in b['vm_headers'] if hp}):
        path=unb64(hp).decode();raw=f.read(path);e=entries[path];rows,conditions,_=pp_facts(path.encode(),raw,e['blob_oid']);definitions=[]
        for m in re.finditer(rb'^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)[^\r\n]*',raw,re.M):
            if m[1].decode() in MACHINE_GUARDS|{'USE_DEBUGGER'}:definitions.append({'symbol':m[1].decode(),'evidence':evidence(path.encode(),raw,m.start(),m.end(),e['blob_oid']),'condition_ids':next((r[2] for r in rows if r[0]<=m.start()<r[1]),[])})
        capabilities.append({'path_bytes_base64':hp,'source_sha256':sha(raw),'blob_oid':e['blob_oid'],'conditions':conditions,'definitions':definitions,'applicability':'literal VM header fact; guards not assumed true'})
    stats={'constructors':len(android),'raw_addNode_calls':sum(len(d['templates']) for d in android),'expanded_or_symbolic_instances':sum(len(d['instances']) for d in android),'proven_literal_loops':sum(l['proof'] is not None for d in android for l in d['loops']),'unresolved_loops':sum(l['proof'] is None for d in android for l in d['loops']),'instance_categories':dict(Counter(n['category'] for d in android for n in d['instances'])),'command_categories':dict(Counter(c['category'] for c in ledger)),'command_keys':len(ledger),'rc_difference_dispositions':dict(Counter(r['disposition'] for r in diff)),'invoke_case_labels':{h['platform']:sum(l['expression'].startswith('ID_') for g in h['invoke_groups'] for l in g['labels']) for h in handlers},'query_operations':{h['platform']:len(h['query_operations']) for h in handlers}}
    dataset={'schema_version':'menu-review-draft-v1','status':'proposal-pending-independent-review-and-boss-approval','authority':{'path':RULING,'sha256':f.hashes[RULING],'scope':'derive/classify/propose; NOT product authorization'},'identity':{'platform':'wasm','frontend':'gui','machine':'x1turbo'},'layers':{'raw_source':'raw bytes/evidence in constructor+handler registries and RC IR input','derived':'source hierarchy/loop instances/guarded actions and categories','proposal':'all Android instances retained; RC exclusions explicitly pending independent review','boss_approved':False},'android_constructors':android,'handler_units':handlers,'commands':ledger,'rc_differences':diff,'literal_bindings':bindings,'platform_feature_sources':backend_sources,'base_menu_initial_state':base_semantics,'machine_capability_sources':capabilities,'unclassified_node_ids':[n['id'] for d in android for n in d['instances'] if n['category']=='unclassified'],'unknown_command_queries':[c['command_key'] for c in ledger if c['query_unresolved_reason']],'unknown_command_invokes':[c['command_key'] for c in ledger if c['invoke_unresolved_reason']],'stats':stats,'runtime_certified':False,'authoring_profile_limit':'tracked afxres provider traced; windows.h missing; no closed RC authoring profile; does not block Android-based proposal','unresolved_prior':['38 conditions','235 symbols','1278 semantic rows','priority223','14 historical unknown','Q-CONFIG','Q-CORE']}
    dataset['decision_inputs']=[{'path':p,'sha256':f.hashes[p]} for p in DECISIONS]
    dataset['common_feature_authority']=common_authority
    dataset['debugger_handoff']={'execution_owner':'single inbox/outbox control plane','console_role':'one of multiple clients; no independent second controller','semantics_reference':'src/debugger.cpp','decision_ref':DECISIONS[2],'source_refs':[{ 'path':p,'sha256':f.hashes[p]} for p in ('src/debugger.cpp','src/vm/debugger.h','src/Android/osd_console.cpp','src/win32/osd_console.cpp')],'targets':['M5 TEM-0035','M6 TEM-0040','TEM-0026 sections6/8 follow-up'],'follow_up':'single plane owns execution/state/arbitration; preserve main-loop/record-stop/wait/coordination effects; no core implementation in TEM0027'}
    menu_keys={c['command_key'] for c in ledger}
    dataset['handler_only_gaps']=[{'platform':h['platform'],'expression':l['expression'],'group_id':g['id'],'source_refs':g['source_refs'],'label_evidence':l['evidence'],'reason':'handler case absent from Android/RC menu command ledger; no menu adoption inferred','rf_note':'Win32 ID_FILTER_RF exists; Android uses ID_FILTER_BLUR; Neo RF41405 retained by Q1, no independent Android RF item or new handler fabricated' if l['expression']=='ID_FILTER_RF' else None} for h in handlers for g in h['invoke_groups'] for l in g['labels'] if l['expression'].startswith('ID_') and symbols.canonical(l['expression']) not in menu_keys]
    target_bindings=[b for b in bindings if b['machine_build_id']=='x1turbo' and preview[0]['path_bytes_base64'] in b['android_paths_bytes_base64']]
    require(bool(target_bindings),'FIRST_TARGET_BINDING','literal x1turbo project/selector/Android source edge')
    removals=[];effective=[];bycommand={c['command_key']:c for c in ledger}
    for node in preview[0]['instances']:
        entry=bycommand.get(node.get('canonical_command_key'));windows_backend=entry and entry['category']=='platform-specific' and bool(set(entry['config_fields'])&{b['config_field'] for b in backend_sources})
        if windows_backend:removals.append({'node_id':node['id'],'command_key':entry['command_key'],'reason':'observed Windows-only backend feature cannot be assumed on wasm; propose exclusion, not approved deletion','evidence_refs':entry['classification_evidence_refs']+[node['template_id']]+[b['id'] for b in backend_sources if b['config_field'] in entry['config_fields']],'independent_review':'pending-operator','boss_approved':False})
        else:effective.append(copy.deepcopy(node))
    counters={}
    for node in effective:node['source_ordinal']=node['ordinal'];node['ordinal']=counters.get(node['parent_id'],0);counters[node['parent_id']]=node['ordinal']+1
    first={'status':'review-proposal-not-product','identity':dataset['identity'],'source_path_bytes_base64':preview[0]['path_bytes_base64'],'base_nodes':preview[0]['instances'],'nodes':effective,'source_templates':preview[0]['templates'],'root_node_ids':[n['id'] for n in effective if n['parent_id']=='external-root'],'proposed_exclusions':removals,'literal_target_bindings':target_bindings,'order_policy':'ROOT then source sibling order; source_ordinal preserved; explicit exclusions pending review','boss_approved':False}
    first['source_root_container_ids']=first['root_node_ids']
    first['top_level_node_ids']=[n['id'] for n in effective if n['parent_id'] in first['source_root_container_ids']]
    first['presentation_contract']='raw Root containers are evidence only; display begins at their ordered children, not a new Root menu'
    from .draft_oracle import validate_draft
    validate_draft(dataset,first,f)
    validate_schema('menu-draft',dataset)
    payload={'menu-draft.json':canonical(dataset),'wasm-gui-x1turbo-proposal.json':canonical(first),'summary.json':canonical(stats)}
    payload['manifest.json']=canonical({'schema_version':'menu-draft-manifest-v1','status':dataset['status'],'identity':dataset['identity'],'producer':f.producer_hashes,'captured_input_digests':dict(f.hashes),'outputs':{p:sha(b) for p,b in payload.items()},'product_approved':False})
    def recheck():f.check();require(producer()==f.producer_hashes,'STALE_PRODUCER','draft closure')
    recheck();hashes={p:sha(b) for p,b in payload.items()}
    if Path(output).exists():require(regular_tree(output)==hashes,'STALE_DRAFT','preserve old proposal; choose a new version')
    else:publish(output,payload,None,f.hashes,ROOT,before_recheck=recheck)
    saved=expected_tree_bytes(output,hashes);validate_draft(strict_load(saved['menu-draft.json']),strict_load(saved['wasm-gui-x1turbo-proposal.json']),f)
    Path(stage).mkdir(parents=True,exist_ok=True);(Path(stage)/'draft-build-result.json').write_bytes(canonical({'dataset':Path(output).absolute().relative_to(ROOT).as_posix(),'stats':stats,'saved_hashes':hashes,'independent_validation':'source ordered tuple/handler/coverage checks passed','product_published':False}));return stats

if __name__=='__main__':
    import argparse
    ap=argparse.ArgumentParser();ap.add_argument('--output',required=True);ap.add_argument('--stage',required=True);a=ap.parse_args();print(json.dumps(build(a.output,a.stage),indent=2))
