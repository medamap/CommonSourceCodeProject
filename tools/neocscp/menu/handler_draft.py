"""Guarded source query/invoke facts; macro bindings remain distinct, never runtime approvals."""
import re
from .cpp_facts import View
from .parser import rid
from ..canonical import b64,unb64,sha

QUERY_NAMES={'CheckMenuItem','CheckMenuRadioItem','EnableMenuItem','SetMenuItemInfo','SetMenuItemThumbnail','AppendMenu','InsertMenu','DeleteMenu','RemoveMenu'}

def substitute(raw,bindings):
    from .lexer import lex
    out=bytearray();last=0
    for t in lex(raw):
        if t.kind=='word' and t.raw.decode() in bindings:
            out.extend(raw[last:t.start]);out.extend(bindings[t.raw.decode()].encode());last=t.end
    out.extend(raw[last:]);return bytes(out)

def features(v,start,end):
    calls=[{'callee':c['callee'],'arguments':[a['text'] for a in c['arguments']],'condition_ids':c['condition_ids'],'runtime_contexts':v.contexts(c['start']),'evidence':c['evidence']} for c in v.calls if start<=c['start']<end and c['name'] not in {m['name'] for m in v.macros}]
    config=[];assignments=[];state_changes=[];ts=v.tokens
    for i,t in enumerate(ts[:-2]):
        if not start<=t.start<end:continue
        if t.raw==b'=' and (i==0 or ts[i-1].raw not in (b'=',b'!',b'<',b'>')) and ts[i+1].raw!=b'=':
            left=i
            while left>0 and ts[left-1].start>=start and ts[left-1].raw not in (b';',b'{',b'}'):left-=1
            right=i+1
            while right+1<len(ts) and ts[right+1].start<end and ts[right].raw not in (b';',b'{',b'}'):right+=1
            state_changes.append({'assignment_operator_offset':t.start,'expression_bytes_base64':b64(v.data[ts[left].start:ts[right].end]),'evidence':v.ev(ts[left].start,ts[right].end),'runtime_contexts':v.contexts(t.start),'ownership':'source assignment; local/global/VM ownership not inferred'})
        if t.raw==b'config' and ts[i+1].raw==b'.' and ts[i+2].kind=='word':config.append({'field':ts[i+2].raw.decode(),'evidence':v.ev(t.start,ts[i+2].end)})
        if t.raw==b'config' and ts[i+1].raw==b'.':
            j=i+3
            while j<len(ts) and ts[j].start<end and ts[j].raw not in (b';',b'{',b'}'):j+=1
            if j<len(ts):
                raw=v.data[t.start:ts[j].end]
                if re.search(rb'(?<![=!<>])=(?!=)|\+=|-=|\^=|\|=|&=',raw):assignments.append({'expression_bytes_base64':b64(raw),'evidence':v.ev(t.start,ts[j].end)})
    return {'calls':calls,'config_references':config,'config_assignments':assignments,'state_changes':state_changes}

def extract(path,raw,oid):
    v=View(path,raw,oid);platform='android' if b'Android/' in path else 'win32';groups=[];expansions=[];functions={b['id']:b for b in v.functions};macros={}
    for m in v.macros:macros.setdefault(m['name'],[]).append(m)
    main=[]
    for b in v.blocks:
        if b['kind']=='switch':
            header=raw[b['header_start']:b['header_end']]
            if re.fullmatch(rb'switch\s*\(\s*(?:wParam|LOWORD\s*\(\s*wParam\s*\))\s*\)\s*',header):main.append(b)
    for switch in main:
        for g in v.case_groups(switch['start']+1,switch['end']-1):
            ends=[m['evidence']['byte_start'] for m in v.macros if g['start']<m['evidence']['byte_start']<g['end']]
            if ends:g['end']=min(ends);g['body_evidence']=v.ev(g['start'],g['end'])
            g.update(dispatch_scope=switch['id'],id=rid(path,g['start'],'invoke-group'),origin_kind='source',source_refs=[g['body_evidence']],platform=platform,body_bytes_base64=b64(raw[g['start']:g['end']]),features=features(v,g['start'],g['end']),runtime_contexts=v.contexts(g['start']),next_group_fallthrough='retained source; no runtime control-flow certification')
            groups.append(g)
        for c in v.calls:
            if not switch['start']<c['start']<switch['end'] or c['name'] not in macros:continue
            for macro in macros[c['name']]:
                if len(macro['parameters'])!=len(c['arguments']):continue
                bindings=dict(zip(macro['parameters'],[a['text'] for a in c['arguments']]))
                body=substitute(unb64(macro['body_bytes_base64']),bindings);key=rid(path,c['start'],'macro-expansion')+':'+str(macro['evidence']['byte_start']);virtual=View(key.encode(),body,'derived-not-source')
                expansions.append({'id':key,'macro':macro,'call_evidence':c['evidence'],'bindings':bindings,'call_condition_ids':c['condition_ids'],'expanded_bytes_base64':b64(body),'expanded_sha256':sha(body)})
                for g in virtual.case_groups(0,len(body)):
                    g.update(dispatch_scope=key,id=key+':'+str(g['start']),origin_kind='virtual-macro',virtual_source_id=key,source_refs=[macro['evidence'],c['evidence']],platform=platform,condition_ids=macro['condition_ids']+c['condition_ids'],body_bytes_base64=b64(body[g['start']:g['end']]),features=features(virtual,g['start'],g['end']),runtime_contexts=v.contexts(c['start']),next_group_fallthrough='retained macro source; no runtime control-flow certification')
                    groups.append(g)
    queries=[]
    for c in v.calls:
        if c['name'] not in QUERY_NAMES or c['function_id'] is None:continue
        function=functions[c['function_id']];formal=[]
        for p in function['parameters']:
            words=re.findall(r'[A-Za-z_]\w*',p);formal.append(words[-1] if words else '')
        used={name for name in formal if any(re.search(r'\b'+re.escape(name)+r'\b',a['text']) for a in c['arguments']) and name.startswith('ID_')}
        sites=[x for x in v.calls if x['name']==function['name'] and x['function_id'] is not None and len(x['arguments'])==len(formal)] if used else [None]
        if not sites:sites=[None]
        for site in sites:
            bindings=dict(zip(formal,[a['text'] for a in site['arguments']])) if site else {}
            args=[substitute(a['text'].encode(),bindings).decode() for a in c['arguments']]
            q={'id':c['id']+(':'+str(site['start']) if site else ''),'platform':platform,'operation':c['name'],'callee':c['callee'],'arguments':args,'original_arguments':[a['text'] for a in c['arguments']],'function':function['name'],'function_id':function['id'],'function_evidence':v.ev(function['header_start'],function['end']),'bindings':bindings,'source_refs':[c['evidence']]+([site['evidence']] if site else []),'condition_ids':c['condition_ids']+(site['condition_ids'] if site else []),'runtime_contexts':v.contexts(c['start'])+(v.contexts(site['start']) if site else []),'unresolved_reason':'unbound helper ID parameter' if used and not site else None,'value_domain':'legacy platform source; radio bounds NOT adopted to Neo'}
            queries.append(q)
    for group in groups:
        group['source_order_key']=[group['labels'][0]['evidence']['byte_start'],0] if group['origin_kind']=='source' else [group['source_refs'][1]['byte_start'],group['source_refs'][0]['byte_start'],group['labels'][0]['evidence']['byte_start']]
    groups.sort(key=lambda g:g['source_order_key'])
    from .final_facts import attach_flow
    attach_flow(groups)
    function_records=[]
    for function in v.functions:
        function_records.append({'id':function['id'],'name':function['name'],'parameters':function['parameters'],'condition_ids':v.row(function['start'])[2],'evidence':v.ev(function['header_start'],function['end']),'features':features(v,function['start'],function['end'])})
    return {'lexical_call_inventory':v.calls,'function_records':function_records,'platform':platform,'source_path_bytes_base64':b64(path),'source_sha256':sha(raw),'blob_oid':oid,'raw_bytes_base64':b64(raw),'conditions':v.conditions,'blocks':v.blocks,'invoke_groups':groups,'macro_expansions':expansions,'query_operations':queries,'diagnostics':v.diagnostics}
