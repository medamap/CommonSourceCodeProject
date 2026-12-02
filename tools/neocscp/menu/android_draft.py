"""Source-preserving Android hierarchy templates and proven literal loop instances."""
import re,itertools,copy
from .cpp_facts import View
from .parser import rid,string_bytes
from ..canonical import b64,unb64
from .model import require
from .final_facts import loop_obstacle

def constructor(path,raw,oid):
    v=View(path,raw,oid);calls=[c for c in v.calls if c['name']=='addNode'];nodes=[];symbols={};orders={};loops=[]
    byscope={b['id']:b for b in v.blocks}
    for b in v.blocks:
        if b['kind']=='for':
            header=raw[b['header_start']:b['header_end']];m=re.fullmatch(rb'for\s*\(\s*int\s+(\w+)\s*=\s*(\d+)\s*;\s*\1\s*<\s*(\d+)\s*;\s*\1\+\+\s*\)\s*',header)
            proof=None
            if m:
                var=m[1];body=raw[b['start']+1:b['end']-1]
                writes=re.search(rb'\b'+re.escape(var)+rb'\s*(?:=(?!=)|\+=|-=|\+\+|--)|(?:\+\+|--)\s*\b'+re.escape(var)+rb'\b',body)
                if not writes and not loop_obstacle(v,b,var) and 0<=int(m[3])-int(m[2])<=4096:proof={'variable':var.decode(),'begin':int(m[2]),'end_exclusive':int(m[3]),'step':1,'basis':'literal header; no unanalysed transfer/conditional, alias/write or unknown call; menu/value calls only'}
            loops.append({'id':b['id'],'header_evidence':v.ev(b['header_start'],b['header_end']),'body_evidence':v.ev(b['start'],b['end']),'proof':proof,'unresolved_reason':None if proof else (loop_obstacle(v,b,m[1]) if m else None) or 'loop bound/control not proven; retain original collection expression'})
    loopindex={l['id']:l for l in loops}
    for c in calls:
        args=c['arguments'];require(len(args)>=4,'ANDROID_ARITY',c['id']);texts=[a['text'] for a in args]
        prefix=raw[raw.rfind(b'\n',0,c['start'])+1:c['start']];m=re.fullmatch(rb'\s*int\s+(\w+)\s*=\s*',prefix);symbol=m[1].decode() if m else None
        parentexpr=texts[0];visible=[n for n in symbols.get(parentexpr,[]) if n['binding_scope_ids']==c['scope_ids'][:len(n['binding_scope_ids'])]]
        compatible=[n for n in visible if set(n['condition_ids']).issubset(c['condition_ids'])]
        candidates=compatible or visible;parent=None;reason=None
        if parentexpr=='0':parent='external-root'
        elif len(candidates)==1:parent=candidates[0]['id']
        else:reason='parent binding missing or ambiguous in lexical/condition scope'
        literal_label=None
        if re.fullmatch(r'"(?:\\.|[^"\\])*"',texts[1]):
            try:literal_label=string_bytes(texts[1].encode())[0].decode('utf-8')
            except (UnicodeError,ValueError):pass
        node={'id':rid(path,c['evidence']['byte_start'] if c['start']==c['evidence']['byte_start'] else c['start'],'android-menu-node'),'raw_call_id':rid(path,v.tokens[c['token_index']].start,'android-addNode'),
              'parent_id':parent,'parent_candidates':[n['id'] for n in candidates],'parent_expression':parentexpr,'parent_reason':reason,'binding_symbol':symbol,'binding_scope_ids':c['scope_ids'],
              'ordinal_template':orders.get(parent or parentexpr,0),'kind':'popup' if texts[2]=='Category' else 'command' if texts[2]=='Property' else 'unknown',
              'label_expression':texts[1],'label_literal':literal_label,'command_expression':texts[3],'tag_expressions':texts[4:],'arguments':args,'condition_ids':c['condition_ids'],
              'runtime_contexts':v.contexts(c['start']),'loop_ids':[s for s in c['scope_ids'] if s in loopindex],'evidence':c['evidence']}
        orders[parent or parentexpr]=node['ordinal_template']+1;nodes.append(node)
        if symbol:symbols.setdefault(symbol,[]).append(node)
    # Expand only independently provable literal loops. Unknown source collections survive.
    instances=[];inst_orders={};bytemplate={};loopvalues={}
    for n in nodes:
        ls=[loopindex[i] for i in n['loop_ids']];proven=all(l['proof'] is not None for l in ls)
        iterations=list(itertools.product(*[range(l['proof']['begin'],l['proof']['end_exclusive']) for l in ls])) if proven else [()]
        for it in iterations:
            bindings={l['proof']['variable']:i for l,i in zip(ls,it)} if proven else {}
            suffix=''.join('@'+k+'='+str(value) for k,value in sorted(bindings.items()));iid=n['id']+suffix
            parent=n['parent_id']
            if parent not in (None,'external-root'):
                ps=bytemplate.get(parent,[]);matches=[p for p in ps if all(bindings.get(k)==value for k,value in p['iteration_bindings'].items())]
                parent=matches[0]['id'] if len(matches)==1 else None
            command=n['command_expression'];label=n['label_literal']
            for name,value in bindings.items():command=re.sub(r'\b'+re.escape(name)+r'\b',str(value),command)
            dynamic=re.fullmatch(r'"((?:\\.|[^"\\])*)"\s*\+\s*std::to_string\((\w+)(?:\s*([+-])\s*(\d+))?\)',n['label_expression'])
            if dynamic and dynamic[2] in bindings:label=string_bytes(('"'+dynamic[1]+'"').encode())[0].decode('utf-8')+str(bindings[dynamic[2]]+(int(dynamic[4]) if dynamic[3]=='+' else -int(dynamic[4]) if dynamic[3]=='-' else 0))
            obj={'id':iid,'template_id':n['id'],'parent_id':parent,'ordinal':inst_orders.get(parent,0),'iteration_bindings':bindings,'label':label,'label_unresolved_reason':None if label is not None else 'source label expression not proven from literal loop bindings; original expression retained','base_menu_caption':label.replace(',',' ').replace(';',' ') if label is not None else None,'command_expression':command,'kind':n['kind'],'condition_ids':n['condition_ids'],'category':None,'category_evidence_refs':[],'unclassified_reason':None,'expansion_status':'proven-literal-loop' if ls and proven else 'symbolic-collection-unresolved' if ls else 'literal-occurrence'}
            if not proven:obj['expansion_reason']='unproved source loop/control; template and original range retained'
            inst_orders[parent]=obj['ordinal']+1;obj['_execution_key']=[z for l,value in zip(ls,it) for z in (l['header_evidence']['byte_start'],value)]+[n['evidence']['byte_start']] if proven else [n['evidence']['byte_start']]
            instances.append(obj);bytemplate.setdefault(n['id'],[]).append(obj)
    instances.sort(key=lambda n:n['_execution_key']);inst_orders={}
    for n in instances:
        n.pop('_execution_key');n['ordinal']=inst_orders.get(n['parent_id'],0);inst_orders[n['parent_id']]=n['ordinal']+1
    return {'path_bytes_base64':b64(path),'source_sha256':v.ev(0,len(raw))['sha256'],'blob_oid':oid,'raw_bytes_base64':b64(raw),'conditions':v.conditions,'loops':loops,'templates':nodes,'instances':instances,'diagnostics':v.diagnostics}
