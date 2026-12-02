"""Independent regex/token oracle for actual constructors, source handlers and proposal coverage."""
import re,collections,itertools,functools
from ..canonical import b64,unb64,sha,canonical,Refusal
from .oracle import SCAN

def check(ok,reason):
    if not ok:raise Refusal('DRAFT_INDEPENDENT_MISMATCH',reason)

def tokens(data,exclude_pp=False):
    ms=[m for m in SCAN.finditer(data) if not m[0].startswith((b'//',b'/*'))]
    if not exclude_pp:return ms
    ranges=[];ls=data.splitlines(keepends=True);i=0;offset=0;hashes={m.start() for m in ms if m[0]==b'#'}
    while i<len(ls):
        start=offset;line=ls[i];offset+=len(line);i+=1
        if line.lstrip().startswith(b'#') and start+len(line)-len(line.lstrip()) in hashes:
            while line.rstrip(b'\r\n').endswith(b'\\') and i<len(ls):line=ls[i];offset+=len(line);i+=1
            ranges.append((start,offset))
    return [m for m in ms if not any(s<=m.start()<e for s,e in ranges)]

@functools.lru_cache(maxsize=256)
def all_call_occurrences(data):
    return _call_occurrences(data)

def call_occurrences(data,names=None):
    return [c for c in all_call_occurrences(data) if names is None or c[2] in names]

def _call_occurrences(data,names=None):
    ts=tokens(data,True);pairs={};stack=[]
    for i,t in enumerate(ts):
        if t[0]==b'(':stack.append(i)
        elif t[0]==b')' and stack:j=stack.pop();pairs[j]=i
    calls=[]
    for i,t in enumerate(ts[:-1]):
        if not re.fullmatch(rb'[A-Za-z_]\w*',t[0]) or ts[i+1][0]!=b'(' or i+1 not in pairs:continue
        name=t[0].decode()
        if names is not None and name not in names:continue
        if name in ('if','for','while','switch','catch','sizeof','alignof','static_cast','reinterpret_cast','const_cast'):continue
        end=pairs[i+1];args=[];start=i+2;depth=0
        for j in range(i+2,end):
            if ts[j][0] in (b'(',b'[',b'{'):depth+=1
            elif ts[j][0] in (b')',b']',b'}'):depth-=1
            elif ts[j][0]==b',' and not depth:
                args.append(data[ts[start].start():ts[j-1].end()].decode('utf-8','backslashreplace') if start<j else '');start=j+1
        if start<end:args.append(data[ts[start].start():ts[end-1].end()].decode('utf-8','backslashreplace'))
        calls.append((t.start(),ts[end].end(),name,args))
    return calls

@functools.lru_cache(maxsize=256)
def guard_intervals(data):
    stack=[];pos=0;clean=bytearray(data);result=[]
    for token in SCAN.finditer(data):
        if token[0].startswith((b'//',b'/*',b'"',b"'")):
            for i in range(token.start(),token.end()):
                if clean[i] not in (10,13):clean[i]=32
    for line in bytes(clean).splitlines(keepends=True):
        result.append((pos,pos+len(line),tuple(stack)))
        m=re.match(rb'\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b',line)
        if m:
            if m[1] in (b'if',b'ifdef',b'ifndef'):stack.append(pos)
            elif m[1] in (b'elif',b'else'):stack[-1]=pos
            else:stack.pop()
        pos+=len(line)
    return result

def guards_at(data,offset):
    return next(g for s,e,g in guard_intervals(data) if s<=offset<e)

def check_evidence(ev,data):
    s,e=ev['byte_start'],ev['byte_end'];check(0<=s<=e<=len(data),'source bounds');check(ev['sha256']==sha(data) and unb64(ev['raw_bytes_base64'])==data[s:e],'raw source span/hash');check(ev['line']==data.count(b'\n',0,s)+1,'source line')

def verify_constructor(doc,raw):
    check(unb64(doc['raw_bytes_base64'])==raw,'constructor full bytes');expected=call_occurrences(raw,{'addNode'});got=doc['templates'];check(len(got)==len(expected),'call multiplicity')
    starts={n['id']:n['evidence']['byte_start'] for n in got};conditions={c['id']:c['evidence']['byte_start'] for c in doc['conditions']};var={};loop_by_id={l['id']:l for l in doc['loops']}
    independent_loops=[];ts=tokens(raw,True);braces=[];brace_pairs={}
    for t in ts:
        if t[0]==b'{':braces.append(t)
        elif t[0]==b'}':opening=braces.pop();brace_pairs[opening.start()]=t.end()
    clean=bytearray(raw)
    for m in SCAN.finditer(raw):
        if m[0].startswith((b'//',b'/*',b'"',b"'")):
            clean[m.start():m.end()]=b' '*len(m[0])
    for m in re.finditer(rb'for\s*\(\s*int\s+(\w+)\s*=\s*(\d+)\s*;\s*\1\s*<\s*(\d+)\s*;\s*\1\+\+\s*\)\s*\{',bytes(clean)):
        opening=m.end()-1;independent_loops.append((m.start(),opening,brace_pairs[opening],m[1].decode(),int(m[2]),int(m[3])))
    check(len(independent_loops)==len(doc['loops']),'all loop coverage')
    for loop,ind in zip(doc['loops'],independent_loops):
        check(loop['header_evidence']['byte_start']==ind[0] and loop['body_evidence']['byte_start']==ind[1] and loop['body_evidence']['byte_end']==ind[2],'loop source range')
        body=raw[ind[1]+1:ind[2]-1];cleanbody=b' '.join(m[0] for m in tokens(body,True));unsafe=bool(re.search(rb'\b(?:break|continue|return|goto|throw|if|while|do|switch|try|catch)\b',cleanbody)) or any(c[2] not in ('addNode','to_string') for c in call_occurrences(body)) or bool(re.search(rb'&\s*'+ind[3].encode()+rb'\b',cleanbody))
        if loop['proof'] is None:
            check(bool(loop['unresolved_reason']),'unproven reason');continue
        check(not unsafe,'unanalysed loop must not be proven')
        check(loop['proof'] is not None and (loop['proof']['variable'],loop['proof']['begin'],loop['proof']['end_exclusive'])==(ind[3],ind[4],ind[5]),'literal loop proof')
    expected_instances=[]
    for n,(start,end,name,args) in zip(got,expected):
        check_evidence(n['evidence'],raw);check((n['evidence']['byte_start'],n['evidence']['byte_end'])==(start,end),'source occurrence ordered span')
        check([a['text'] for a in n['arguments']]==args,'all ordered argument fields')
        check((n['parent_expression'],n['label_expression'],n['command_expression'],n['tag_expressions'])==(args[0],args[1],args[3],args[4:]),'typed fields match source')
        check(n['kind']==('popup' if args[2]=='Category' else 'command'),'node kind')
        check(tuple(conditions[c] for c in n['condition_ids'])==guards_at(raw,start),'constructor guard preservation')
        prefix=raw[raw.rfind(b'\n',0,start)+1:start];binding=re.fullmatch(rb'\s*int\s+(\w+)\s*=\s*',prefix);symbol=binding[1].decode() if binding else None;check(n['binding_symbol']==symbol,'declaration binding')
        parent=var.get(args[0]);check(n['parent_id']==('external-root' if args[0]=='0' else parent),'parent source binding')
        if symbol:var[symbol]=n['id']
        loops=[l for l in independent_loops if l[1]<start<l[2]]
        for values in itertools.product(*[range(l[4],l[5]) for l in loops]):
            env=dict(zip([l[3] for l in loops],values));cmd=args[3]
            for k,v in env.items():cmd=re.sub(r'\b'+re.escape(k)+r'\b',str(v),cmd)
            label=None;m=re.fullmatch(r'"((?:\\.|[^"\\])*)"(?:\s*\+\s*std::to_string\((\w+)(?:\s*([+-])\s*(\d+))?\))?',args[1])
            if m:
                # Actual constructor literal labels use ASCII and ordinary C string escapes.
                label=bytes(m[1],'utf-8').decode('unicode_escape')+(str(env[m[2]]+(int(m[4]) if m[3]=='+' else -int(m[4]) if m[3]=='-' else 0)) if m[2] in env else '')
            key=[x for l,v in zip(loops,values) for x in (l[0],v)]+[start];expected_instances.append((key,n['id'],env,parent if args[0]!='0' else 'external-root',label,cmd))
    expected_instances.sort(key=lambda x:x[0]);check(len(expected_instances)==len(doc['instances']),'expanded occurrence coverage')
    ords={}
    for n,(_,tid,env,parent,label,cmd) in zip(doc['instances'],expected_instances):
        check((n['template_id'],n['iteration_bindings'],n['label'],n['command_expression'])==(tid,env,label,cmd),'expanded ordered label/command/iteration')
        check(n['base_menu_caption']==(label.replace(',',' ').replace(';',' ') if label is not None else None),'BaseMenu caption delimiter normalization')
        if parent not in (None,'external-root'):
            possible=[p for p in doc['instances'] if p['template_id']==parent and all(env.get(k)==v for k,v in p['iteration_bindings'].items())];parent=possible[0]['id'] if len(possible)==1 else None
        check(n['parent_id']==parent,'expanded parent');ordinal=ords.get(parent,0);ords[parent]=ordinal+1;check(n['ordinal']==ordinal,'expanded sibling order')
        check(n['category'] in ('common','platform-specific','machine-specific','unclassified'),'category domain')
        check(bool(n['unclassified_reason']) if n['category']=='unclassified' else n['unclassified_reason'] is None,'unclassified reason')
    return len(got),len(doc['instances'])

def independent_substitution(data,bindings):
    out=bytearray();last=0
    for m in SCAN.finditer(data):
        if re.fullmatch(rb'[A-Za-z_]\w*',m[0]) and m[0].decode() in bindings:
            out.extend(data[last:m.start()]);out.extend(bindings[m[0].decode()].encode());last=m.end()
    out.extend(data[last:]);return bytes(out)

def verify_handler(h,raw):
    check(unb64(h['raw_bytes_base64'])==raw and sha(raw)==h['source_sha256'],'handler full source')
    clean=bytearray(raw)
    for m in SCAN.finditer(raw):
        if m[0].startswith((b'//',b'/*',b'"',b"'")):clean[m.start():m.end()]=b' '*len(m[0])
    # Exclude entire logical preprocessor declarations, including macro bodies.
    offset=0;ls=raw.splitlines(keepends=True);i=0;macro_defs={}
    while i<len(ls):
        start=offset;line=ls[i];offset+=len(line);i+=1
        if line.lstrip().startswith(b'#'):
            joined=line
            while line.rstrip(b'\r\n').endswith(b'\\') and i<len(ls):line=ls[i];joined+=line;offset+=len(line);i+=1
            clean[start:offset]=b' '*len(joined)
            norm=re.sub(rb'\\\r?\n',b' ',joined).strip();m=re.match(rb'#\s*define\s+(\w+)\(([^)]*)\)(.*)',norm,re.S)
            if m:macro_defs[(m[1].decode(),start)]=([p.strip().decode() for p in m[2].split(b',')],m[3].lstrip())
    expected_real=[(m.start(),m.end(),raw[m.start(1):m.end(1)].strip().decode()) for m in re.finditer(rb'\bcase\s+(ID_[^:\r\n]+?)\s*:',bytes(clean))]
    got_real=[]
    for g in h['invoke_groups']:
        if g['origin_kind']=='source':
            for l in g['labels']:
                if l['expression'].startswith('ID_'):got_real.append((l['evidence']['byte_start'],l['evidence']['byte_end'],l['expression']))
            check_evidence(g['body_evidence'],raw)
    check(got_real==expected_real,'all direct case ordered tuples')
    allcalls=call_occurrences(raw);source_calls={c[0]:c for c in allcalls};menu_macro_names={key[0] for key,value in macro_defs.items() if re.search(rb'\bcase\s+ID_',value[1])}
    expected_macro_calls=[c for c in allcalls if c[2] in menu_macro_names]
    check(len(expected_macro_calls)==len(h['macro_expansions']),'all parameterized macro calls')
    for expansion,call in zip(h['macro_expansions'],expected_macro_calls):
        macro=expansion['macro'];key=(macro['name'],macro['evidence']['byte_start']);check(key in macro_defs,'actual macro declaration');formal,body=macro_defs[key];check(formal==macro['parameters'],'ordered macro formals');bindings=dict(zip(formal,call[3]));check(bindings==expansion['bindings'],'actual macro arguments')
        expanded=independent_substitution(body,bindings);check(unb64(expansion['expanded_bytes_base64'])==expanded,'complete expanded macro bytes');check_evidence(expansion['call_evidence'],raw)
        expected=[m[1].strip().decode() for m in re.finditer(rb'\bcase\s+(ID_[^:]+?)\s*:',expanded)]
        got=[l['expression'] for g in h['invoke_groups'] if g.get('virtual_source_id')==expansion['id'] for l in g['labels'] if l['expression'].startswith('ID_')];check(got==expected,'all expanded case ordered expressions')
    virtual_sources={e['id']:unb64(e['expanded_bytes_base64']) for e in h['macro_expansions']}
    for g in h['invoke_groups']:
        source=raw if g['origin_kind']=='source' else virtual_sources[g['virtual_source_id']]
        verify_features(g['features'],source,g['start'],g['end'])
    for q in h['query_operations']:
        for ev in q['source_refs']:check_evidence(ev,raw)
        ev=q['source_refs'][0];physical=[c for c in allcalls if c[1]==ev['byte_end'] and c[2]==q['operation']];check(len(physical)==1,'actual query call');check(physical[0][3]==q['original_arguments'],'query original args')
        check([independent_substitution(a.encode(),q['bindings']).decode() for a in q['original_arguments']]==q['arguments'],'bound query arguments')
        check_evidence(q['function_evidence'],raw)
        if len(q['source_refs'])>1:
            site=[c for c in allcalls if c[1]==q['source_refs'][1]['byte_end'] and c[2]==q['function']]
            declaration=[c for c in allcalls if c[0]==q['function_evidence']['byte_start'] and c[2]==q['function']]
            check(len(site)==len(declaration)==1,'helper definition/call source')
            formal=[re.findall(r'[A-Za-z_]\w*',p)[-1] for p in declaration[0][3]]
            check(dict(zip(formal,site[0][3]))==q['bindings'],'actual helper binding map')
    query_names={'CheckMenuItem','CheckMenuRadioItem','EnableMenuItem','SetMenuItemInfo','SetMenuItemThumbnail','AppendMenu','InsertMenu','DeleteMenu','RemoveMenu'}
    fnblocks=[b for b in h['blocks'] if b['kind']=='function']
    physical={c[1] for c in allcalls if c[2] in query_names and any(b['start']<c[0]<b['end'] for b in fnblocks)}
    check(physical=={q['source_refs'][0]['byte_end'] for q in h['query_operations']},'complete physical query operation coverage')
    verify_flow(h)
    return len(expected_real)+sum(len([l for g in h['invoke_groups'] if g.get('virtual_source_id')==e['id'] for l in g['labels'] if l['expression'].startswith('ID_')]) for e in h['macro_expansions'])

def validate_draft(dataset,first,frozen):
    from .oracle import verify_rc
    for rc in frozen.json('persistent_datas/menu/inventory-v3/rc-ir.json'):verify_rc(rc,frozen.read(unb64(rc['path_bytes_base64']).decode()))
    check(dataset['layers']['boss_approved'] is False and dataset['status']=='proposal-pending-independent-review-and-boss-approval','approval separation')
    totals=[verify_constructor(d,frozen.read(unb64(d['path_bytes_base64']).decode())) for d in dataset['android_constructors']]
    for h in dataset['handler_units']:verify_handler(h,frozen.read(unb64(h['source_path_bytes_base64']).decode()))
    instance_ids=[n['id'] for d in dataset['android_constructors'] for n in d['instances']];check(len(instance_ids)==len(set(instance_ids)),'no duplicate occurrence IDs')
    commands={c['command_key']:c for c in dataset['commands']};groups={g['id']:g for h in dataset['handler_units'] for g in h['invoke_groups']};queries={q['id']:q for h in dataset['handler_units'] for q in h['query_operations']}
    for c in commands.values():
        check(bool(c['unclassified_reason']) if c['category']=='unclassified' else c['unclassified_reason'] is None,'command classification reason')
        check(all(r['group_id'] in groups and r['alias_ordinal']<len(groups[r['group_id']]['labels']) for r in c['invoke_refs']),'invoke referential coverage')
        check(all(r['operation_id'] in queries for r in c['query_refs']),'query referential coverage')
        check(bool(c['query_unresolved_reason']) if not c['query_refs'] else c['query_unresolved_reason'] is None,'query unresolved reason')
    for d in dataset['android_constructors']:
        for n in d['instances']:
            check(n['proposal_disposition']=='retain-for-independent-review','no silent Android removal')
            if n['kind']=='command':check(n['canonical_command_key'] in commands and n['category']==commands[n['canonical_command_key']]['category'],'command category reference')
    selected=[d for d in dataset['android_constructors'] if unb64(d['path_bytes_base64'])==b'src/Android/menu/x1turbo.cpp'];check(len(selected)==1,'target constructor');check(first['base_nodes']==selected[0]['instances'] and first['source_templates']==selected[0]['templates'],'target base hierarchy/order/category')
    excluded={r['node_id'] for r in first['proposed_exclusions']};base_ids={n['id'] for n in first['base_nodes']};commands_by_key={c['command_key']:c for c in dataset['commands']};backend_fields={b['config_field'] for b in dataset['platform_feature_sources']}
    expected_excluded={n['id'] for n in first['base_nodes'] if n.get('canonical_command_key') in commands_by_key and commands_by_key[n['canonical_command_key']]['category']=='platform-specific' and set(commands_by_key[n['canonical_command_key']]['config_fields'])&backend_fields}
    check(excluded==expected_excluded,'target exclusions derived only from observed backend evidence')
    check(excluded|{n['id'] for n in first['nodes']}==base_ids and not excluded&{n['id'] for n in first['nodes']},'every target base item retained or explicit review exclusion')
    ords={}
    for node in first['nodes']:
        original=next(n for n in first['base_nodes'] if n['id']==node['id']);copy=dict(node);copy.pop('source_ordinal');copy['ordinal']=original['ordinal'];check(copy==original,'target all fields/source ordinal/category')
        check(node['source_ordinal']==original['ordinal'] and node['ordinal']==ords.get(node['parent_id'],0),'target effective sibling order');ords[node['parent_id']]=node['ordinal']+1
    check(first['literal_target_bindings'] and all(b['machine_build_id']=='x1turbo' for b in first['literal_target_bindings']),'target literal identity')
    check(all(r['reason'] and r['independent_review']=='pending-operator' and not r['boss_approved'] for r in dataset['rc_differences']),'explicit RC removals/differences review')
    check(dataset['stats']['raw_addNode_calls']==sum(x[0] for x in totals) and dataset['stats']['expanded_or_symbolic_instances']==sum(x[1] for x in totals),'totals as supplemental check')
    labels=frozen.json('persistent/resource-labels/labels.json')
    expected_common={l['symbol'] for l in labels['labels'] if any(741<=d['evidence']['line_start']<=814 for d in l['definitions'])}|{'ID_FILTER_NONE','ID_FILTER_BLUR','ID_FILTER_RGB','ID_FILTER_GREEN','ID_FILTER_RF','ID_FILTER_DOT','ID_FILTER_SUPERIMPOSE'}
    check(set(dataset['common_feature_authority'])==expected_common,'fixed Q1/Q2 source definition membership')
    for decision in dataset['decision_inputs']:check(sha(frozen.read(decision['path']))==decision['sha256'],'decision input hash')
    check(dataset['debugger_handoff']['execution_owner']=='single inbox/outbox control plane','latest debugger decision')
    check(first['source_root_container_ids']==[n['id'] for n in first['nodes'] if n['parent_id']=='external-root'],'raw roots')
    check(first['top_level_node_ids']==[n['id'] for n in first['nodes'] if n['parent_id'] in first['source_root_container_ids']],'display starts with root children')
    values={}
    for label in labels['labels']:
        nums={d['integer_decimal'] for d in label['definitions']}
        if len(nums)==1 and None not in nums:values[label['symbol']]=int(next(iter(nums)))
    def gapkey(expr):
        expr=''.join(expr.split());m=re.fullmatch(r'(ID_\w+)\+(\d+)',expr)
        if not m:return expr
        if int(m[2])==0:return m[1]
        base=re.fullmatch(r'(.*?)(\d+)',m[1])
        if base:
            candidate=base[1]+str(int(base[2])+int(m[2]))
            if candidate in values and m[1] in values and values[candidate]-values[m[1]]==int(m[2]):return candidate
        return expr
    sourcekeys={c['command_key'] for c in dataset['commands']};expected_gaps=[(h['platform'],g['id'],l['expression']) for h in dataset['handler_units'] for g in h['invoke_groups'] for l in g['labels'] if l['expression'].startswith('ID_') and gapkey(l['expression']) not in sourcekeys]
    # Actual handler labels are literal IDs; arithmetic forms retain the independent correspondence checks below.
    got_gaps=[(g['platform'],g['group_id'],g['expression']) for g in dataset['handler_only_gaps']]
    check(got_gaps==expected_gaps,'handler-only gap occurrence coverage')
    verify_semantic_links(dataset)
    verify_command_correspondence(dataset,frozen.json('persistent/resource-labels/labels.json'),frozen.json('persistent_datas/menu/inventory-v3/rc-ir.json'))
    verify_rc_differences(dataset,frozen.json('persistent_datas/menu/inventory-v3/rc-ir.json'))
    base=frozen.read('src/Android/menu/BaseMenu.h');check_evidence(dataset['base_menu_initial_state']['evidence'],base)
    backend_source=frozen.read('src/win32/osd.h')
    for backend in dataset['platform_feature_sources']:
        for ev in backend['source_refs']:check_evidence(ev,backend_source)
    for cap in dataset['machine_capability_sources']:
        source=frozen.read(unb64(cap['path_bytes_base64']).decode());check(sha(source)==cap['source_sha256'],'capability source hash')
        for definition in cap['definitions']:check_evidence(definition['evidence'],source)
    return True

# A second extraction of handler body facts; independent scanner and operation tuple checks.
def verify_features(feature,raw,start,end):
    macro_names={m[1].decode() for m in re.finditer(rb'^[ \t]*#[ \t]*define[ \t]+(\w+)\(',raw,re.M)}
    expected=[c for c in call_occurrences(raw) if start<=c[0]<end and c[2] not in macro_names]
    got=[]
    for call in feature['calls']:
        check_evidence(call['evidence'],raw);name=re.findall(r'[A-Za-z_]\w*',call['callee'])[-1]
        got.append((name,call['arguments'],call['evidence']['byte_end']))
    check(got==[(c[2],c[3],c[1]) for c in expected],'ordered body calls/arguments coverage')
    refs=[x for x in all_config_refs(raw) if start<=x[1]<end]
    check(refs==[(c['field'],c['evidence']['byte_start'],c['evidence']['byte_end']) for c in feature['config_references']],'all config references')
    for assignment in feature['config_assignments']:check_evidence(assignment['evidence'],raw)

def verify_semantic_links(dataset):
    conditions={c['id']:c for h in dataset['handler_units'] for c in h['conditions']};groups={g['id']:g for h in dataset['handler_units'] for g in h['invoke_groups']};queries={q['id']:q for h in dataset['handler_units'] for q in h['query_operations']}
    hardware=set('USE_BOOT_MODE USE_CPU_TYPE USE_SPECIAL_RESET USE_DIPSWITCH USE_OPTION_SWITCH USE_DEVICE_TYPE USE_DRIVE_TYPE USE_KEYBOARD_TYPE USE_MOUSE_TYPE USE_JOYSTICK_TYPE USE_SOUND_TYPE USE_MONITOR_TYPE USE_PRINTER_TYPE USE_SERIAL_TYPE USE_FLOPPY_DISK USE_QUICK_DISK USE_HARD_DISK USE_TAPE USE_CART USE_COMPACT_DISC USE_LASER_DISC USE_BUBBLE USE_BINARY_FILE'.split());pfset={'USE_D3D9','USE_DDRAW','USE_DSHOW','USE_VIDEO_CAPTURE','USE_DIRECTSHOW','USE_DIRECTDRAW'}
    backend=re.compile(r'\b(?:Dwm\w*|DirectDraw\w*|DirectShow\w*|ANativeWindow\w*|egl\w*|JNIEnv|Vulkan\w*)\b|config\.(?:use_d3d9|use_direct2d1|use_direct3d9|use_opengl|use_opengles\w*)')
    for c in dataset['commands']:
        names=set();calls=set();fields=set();platforms=set()
        for ref in c['invoke_refs']:
            group=groups[ref['group_id']];label=group['labels'][ref['alias_ordinal']];check(label['expression']==ref['source_expression'],'source command/alias link');platforms.add(ref['platform'])
            for cid in ref['condition_ids']:
                if cid in conditions:
                    for token in SCAN.finditer(unb64(conditions[cid]['expression_bytes_base64'])):
                        if re.fullmatch(rb'USE_\w+',token[0]):names.add(token[0].decode())
            calls.update(r['callee'] for r in group['features']['calls']);fields.update(r['field'] for r in group['features']['config_references'])
        check(fields==set(c['config_fields']) and calls==set(c['source_calls']),'command action summary')
        behavior=' '.join(calls)+' '+' '.join('config.'+x for x in fields)
        if c['invoke_refs'] and c['rc_occurrence_refs'] and re.fullmatch(r'ID_OPEN_DEBUGGER[0-7]',c['command_key']):category='machine-specific'
        elif hardware&names:category='machine-specific'
        elif pfset&names or backend.search(behavior):category='platform-specific'
        elif platforms=={'android','win32'} and (fields or calls):category='common'
        elif c['command_key'] in dataset.get('common_feature_authority',{}):category='common'
        else:category='unclassified'
        check(c['category']==category,'source rule category rederivation')
    for d in dataset['android_constructors']:
        index={n['id']:n for n in d['instances']}
        for node in d['instances']:
            check(node['parent_id']=='external-root' or node['parent_id'] in index,'instance parent existence')
            if node['kind']=='popup' and node['parent_id']!='external-root':
                children=[n for n in d['instances'] if n['parent_id']==node['id']];cats={n['category'] for n in children};expected=next(iter(cats)) if len(cats)==1 and 'unclassified' not in cats else 'unclassified';check(node['category']==expected,'container category from actual children')
    return True

@functools.lru_cache(maxsize=256)
def all_config_refs(raw):
    clean=bytearray(raw)
    for m in SCAN.finditer(raw):
        if m[0].startswith((b'//',b'/*',b'"',b"'")):clean[m.start():m.end()]=b' '*len(m[0])
    pos=0;continuation=False
    for line in raw.splitlines(keepends=True):
        directive=continuation or line.lstrip().startswith(b'#')
        if directive:clean[pos:pos+len(line)]=b' '*len(line)
        continuation=directive and line.rstrip(b'\r\n').endswith(b'\\');pos+=len(line)
    return [(m[1].decode(),m.start(),m.end()) for m in re.finditer(rb'\bconfig\s*\.\s*([A-Za-z_]\w*)',bytes(clean))]

def verify_command_correspondence(dataset,labels,rcs):
    values={}
    for label in labels['labels']:
        alternatives={d['integer_decimal'] for d in label['definitions']}
        if len(alternatives)==1 and None not in alternatives:values[label['symbol']]=int(next(iter(alternatives)))
    def key(expr):
        expr=''.join(expr.split());m=re.fullmatch(r'(ID_\w+)\+(\d+)',expr)
        if not m:return expr
        if int(m[2])==0:return m[1]
        base=re.fullmatch(r'(.*?)(\d+)',m[1])
        if base:
            candidate=base[1]+str(int(base[2])+int(m[2]))
            if candidate in values and m[1] in values and values[candidate]-values[m[1]]==int(m[2]):return candidate
        return expr
    actual_keys={key(n['command_expression']) for d in dataset['android_constructors'] for n in d['instances'] if n['kind']=='command'}|{n['command_key'] for d in rcs for n in d['nodes'] if n['kind']=='command'}
    check(actual_keys=={c['command_key'] for c in dataset['commands']},'every source command expression present, no substitution')
    invokes=collections.defaultdict(list)
    for h in dataset['handler_units']:
        check(h['invoke_groups']==sorted(h['invoke_groups'],key=lambda g:g['source_order_key']),'source and macro invocation group order')
        for g in h['invoke_groups']:
            for index,label in enumerate(g['labels']):
                if label['expression'].startswith('ID_'):invokes[key(label['expression'])].append((g['id'],index,h['platform']))
    def relation(command,target,contexts):
        if key(target)==command:return True
        base=re.match(r'^\s*(ID_\w*0)\s*\+',target)
        if not base:return False
        prefix=base[1][:-1];m=re.fullmatch(re.escape(prefix)+r'(\d+)',command)
        if not m or base[1] not in values or command not in values or values[command]-values[base[1]]!=int(m[1]):return False
        limits=[]
        for context in contexts:
            raw=unb64(context['expression_bytes_base64']);bound=re.search(rb'for\s*\(\s*int\s+\w+\s*=\s*0\s*;\s*\w+\s*<\s*(\d+)',raw)
            if bound:limits.append(int(bound[1]))
        return int(m[1])<limits[-1] if limits else True
    for command in dataset['commands']:
        k=command['command_key'];check([(r['group_id'],r['alias_ordinal'],r['platform']) for r in command['invoke_refs']]==invokes[k],'complete per-command invoke correspondence')
        expected=[]
        for h in dataset['handler_units']:
            for q in h['query_operations']:
                a=q['arguments'];method='->' in q['callee'] or '.' in q['callee'];off=0 if method else 1;op=q['operation'];targets=[];first=last=None
                if op=='CheckMenuRadioItem' and len(a)>=off+3:targets=a[off:off+3];first,last=a[off:off+2]
                elif op in ('CheckMenuItem','EnableMenuItem','SetMenuItemInfo','SetMenuItemThumbnail') and len(a)>off+1:targets=[a[off]]
                elif op=='AppendMenu' and len(a)>2:targets=[a[2]]
                elif op=='InsertMenu' and len(a)>3:targets=[a[3]]
                elif op in ('DeleteMenu','RemoveMenu') and len(a)>1:targets=[a[1]]
                matched=any(relation(k,t,q['runtime_contexts']) for t in targets)
                if first and last:
                    f,l,c=[re.fullmatch(r'(.*?)(\d+)',key(x)) for x in (first,last,k)]
                    if f and l and c and f[1]==l[1]==c[1] and all(key(x) in values for x in (first,last,k)) and values[key(first)]<=values[k]<=values[key(last)]:matched=True
                if matched:expected.append((q['id'],h['platform']))
        check(expected==[(r['operation_id'],r['platform']) for r in command['query_refs']],'complete per-command query correspondence')
        expected_rc=[n['id'] for d in rcs for n in d['nodes'] if n['kind']=='command' and n['command_key']==k];check(command['rc_occurrence_refs']==expected_rc,'source RC command occurrence support')

def verify_rc_differences(dataset,rcs):
    ad={d['path_bytes_base64']:d for d in dataset['android_constructors']};rc={d['path_bytes_base64']:d for d in rcs};expected=[];seen=set();mapped=set()
    for b in dataset['literal_bindings']:
        for ap in b['android_paths_bytes_base64']:
            if ap not in ad:continue
            identity=(ap,b['rc_path_bytes_base64'],b['selector'],b['machine_build_id'])
            if identity in seen:continue
            seen.add(identity);mapped.add(b['rc_path_bytes_base64'])
            for n in rc[b['rc_path_bytes_base64']]['nodes']:expected.append((b['machine_build_id'],b['selector'],ap,b['rc_path_bytes_base64'],n))
    for d in rcs:
        if d['path_bytes_base64'] not in mapped:
            for n in d['nodes']:expected.append((None,None,None,d['path_bytes_base64'],n))
    check(len(expected)==len(dataset['rc_differences']),'every RC correspondence occurrence')
    for row,(machine,selector,ap,rp,node) in zip(dataset['rc_differences'],expected):
        check((row['machine_build_id'],row['selector'],row['android_path_bytes_base64'],row['rc_path_bytes_base64'],row['rc_node_id'],row['rc_kind'],row['rc_evidence'])==(machine,selector,ap,rp,node['id'],node['kind'],node['evidence']),'ordered RC difference source tuple')
        candidates=[n['id'] for n in ad[ap]['instances'] if n.get('canonical_command_key')==node['command_key']] if ap and node['kind']=='command' else []
        check(row['android_candidates']==candidates,'RC candidate occurrence multiplicity')
        status='unclassified-no-Android-literal-binding' if ap is None else 'retained-command-candidate' if candidates else 'proposed-exclusion-independent-review' if node['kind'] in ('command','separator') else 'unclassified-container-correspondence'
        check(row['disposition']==status,'RC disposition independently derived')


def verify_flow(handler):
    gs=handler['invoke_groups'];byid={g['id']:g for g in gs}
    for i,g in enumerate(gs):
        words=[t[0] for t in tokens(unb64(g['body_bytes_base64']))]
        unsafe=bool(set(words)&{b'if',b'for',b'while',b'switch',b'goto',b'return',b'throw',b'try',b'catch',b'continue',b'#',b'?',b'{',b'}'}) or (b'break' in words and words[-2:]!=[b'break',b';']) or words.count(b'break')>1
        flatbreak=not unsafe and words[-2:]==[b'break',b';'];nextg=gs[i+1] if i+1<len(gs) and gs[i+1]['dispatch_scope']==g['dispatch_scope'] else None
        flow=g['flow'];check(bool(flow['unresolved_reason'])==(unsafe or (not flatbreak and nextg is None)),'independent case flow limit')
        check(flow['next_group_id']==(nextg['id'] if nextg and not unsafe and not flatbreak else None),'independent fallthrough successor')
        chain=[];cur=g
        while cur:
            check(cur['id'] not in chain,'no invoke chain cycle');chain.append(cur['id']);nxt=cur['flow']['next_group_id'];cur=byid[nxt] if nxt else None
        check(chain==g['invoke_chain']['group_ids'],'complete linear fallthrough action chain')
        check(bool(g['invoke_chain']['unresolved_reason'])==bool(byid[chain[-1]]['flow']['unresolved_reason']),'chain unresolved tail')
