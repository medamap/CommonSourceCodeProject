"""Typed graph, ordered overlays and explicit, three-valued authoring selection."""
import copy,re
from ..canonical import Refusal,canonical,sha,unb64
from .parser import string_bytes

def require(ok,code,detail):
    if not ok:raise Refusal(code,detail)

def validate(nodes,roots,definitions=None):
    ids=[n['id'] for n in nodes];require(len(ids)==len(set(ids)),'DUPLICATE_NODE','node IDs')
    idx={n['id']:n for n in nodes};siblings={}
    require(not set(idx)&set(roots),'ROOT_NODE_COLLISION','resource and node identities')
    for n in nodes:
        require(n['kind'] in ('popup','command','separator'),'NODE_KIND',n['id'])
        require(n['parent_id'] in roots or n['parent_id'] in idx,'ORPHAN',n['id'])
        if n['parent_id'] in idx:require(idx[n['parent_id']]['kind']=='popup','NON_POPUP_PARENT',n['id'])
        require(type(n['ordinal']) is int and 0<=n['ordinal']<=2**53-1,'ORDINAL',n['id'])
        siblings.setdefault(n['parent_id'],[]).append(n['ordinal'])
        chain=set();p=n['id']
        while p in idx:
            require(p not in chain,'CYCLE',p);chain.add(p);p=idx[p]['parent_id']
        require(p in roots and n['menu_id']==p,'RESOURCE_ASSOCIATION',n['id'])
        key=n['command_key']
        if n['kind']=='command':
            require(isinstance(key,str) and bool(re.fullmatch(r'[A-Za-z_]\w*',key)),'INVALID_COMMAND_KEY',str(key))
            if definitions is not None: require(key in definitions,'MISSING_DEFINITION',key)
        else:require(key is None,'NON_COMMAND_KEY',n['id'])
        require(isinstance(n['flags'],list) and all(isinstance(f,str) for f in n['flags']),'FLAGS',n['id'])
    for p,values in siblings.items():require(sorted(values)==list(range(len(values))),'REORDER_OR_DUPLICATE',p)
    return True

def condition_states(doc,macros):
    """Boolean expressions supported by the observed corpus; missing is unknown."""
    result={};index={c['id']:c for c in doc['conditions']}
    def expr(s):
        tokens=re.findall(r'defined|[A-Za-z_]\w*|[01]|&&|\|\||[!()]',s)
        if ''.join(tokens)!=re.sub(r'\s+','',s):return None
        at=0
        def atom():
            nonlocal at
            t=tokens[at];at+=1
            if t=='!':
                v=atom();return None if v is None else not v
            if t=='(':
                v=disj();require(tokens[at]==')','EXPRESSION',s);at+=1;return v
            if t=='defined':
                par=tokens[at]=='('
                if par:at+=1
                name=tokens[at];at+=1
                if par:require(tokens[at]==')','EXPRESSION',s);at+=1
                return macros.get(name,{}).get('defined')
            if t in ('0','1'):return t=='1'
            m=macros.get(t,{})
            if m.get('defined') is False:return False
            return bool(int(m['value'])) if m.get('defined') is True and str(m.get('value')) in ('0','1') else None
        def conj():
            nonlocal at
            v=atom()
            while at<len(tokens) and tokens[at]=='&&':at+=1;w=atom();v=False if v is False or w is False else None if None in (v,w) else True
            return v
        def disj():
            nonlocal at
            v=conj()
            while at<len(tokens) and tokens[at]=='||':at+=1;w=conj();v=True if v is True or w is True else None if None in (v,w) else False
            return v
        try:
            v=disj();return v if at==len(tokens) else None
        except (IndexError,ValueError):return None
    def local(c):
        s=unb64(c['value_bytes_base64']).decode('ascii')
        if c['name'] in ('ifdef','ifndef'):
            v=macros.get(s.strip(),{}).get('defined');return None if v is None else (v if c['name']=='ifdef' else not v)
        if c['name']=='else':return True
        return expr(s)
    def state(cid):
        if cid in result:return result[cid]
        c=index[cid];v=[state(x) for x in c['condition_ids']]+[local(c)]
        for p in c['branch_prior_ids']:
            w=local(index[p]);v.append(None if w is None else not w)
        result[cid]=False if False in v else None if None in v else True
        return result[cid]
    for cid in index:state(cid)
    return result

def select(doc,profile):
    require(profile.get('kind')=='rc-authoring-profile-v1','AUTHORING_PROFILE','separate authoring profile required')
    require(profile.get('source_sha256')==doc['source_sha256'],'STALE_PROFILE','RC hash')
    macros=profile['macros']
    for k,v in macros.items():require(isinstance(v.get('defined'),bool) and v.get('evidence'),'MACRO_EVIDENCE',k)
    states=condition_states(doc,macros); nodes=[];menus=[]
    def active(obj):
        values=[states[c] for c in obj['condition_ids']]
        if False in values:return False
        require(None not in values,'UNKNOWN_CONDITION',obj['id']);return True
    for m in doc['menus']:
        if active(m):menus.append(m)
    for n in doc['nodes']:
        if n['menu_id'] not in {m['id'] for m in menus} or not active(n):continue
        n=copy.deepcopy(n)
        if n['label_bytes_base64'] is not None and n['label_utf8'] is None:
            cp=profile.get('code_page');require(cp is not None and profile.get('code_page_evidence'),'ENCODING_PROFILE',n['id'])
            require(cp in (932,1252,65001),'ENCODING_UNSUPPORTED',str(cp))
            try:n['label_utf8']=unb64(n['label_bytes_base64']).decode({932:'cp932',1252:'cp1252',65001:'utf-8'}[cp],'strict')
            except UnicodeError as e:raise Refusal('ENCODING_INVALID',str(e)) from e
            n['decode_evidence']=profile['code_page_evidence']
        nodes.append(n)
    keep={n['id'] for n in nodes};roots={m['id'] for m in menus}
    for n in nodes:require(n['parent_id'] in keep|roots,'SELECTED_ORPHAN',n['id'])
    counters={}
    for n in nodes:n['ordinal']=counters.get(n['parent_id'],0);counters[n['parent_id']]=n['ordinal']+1
    return nodes,menus

def apply_overlays(nodes,roots,overlays,definitions,identity):
    nodes=copy.deepcopy(nodes);validate(nodes,roots,definitions);trail=[];replaced=set()
    require([o['layer'] for o in overlays]==['machine','neo-common'],'OVERLAY_ORDER','RC -> machine -> neo-common')
    for overlay in overlays:
        require(overlay['identity']==identity,'OVERLAY_IDENTITY','platform/frontend/machine')
        require(overlay['base_digest']==sha(canonical(nodes)),'STALE_OVERLAY','base_digest')
        require(overlay['status'] in ('fixture-only','approved'),'UNAPPROVED_OVERLAY',overlay['layer'])
        for op in overlay['operations']:
            require(op.get('reason') and op.get('evidence_refs'),'OVERLAY_EVIDENCE',op.get('target_id',''))
            index={n['id']:n for n in nodes};target=index.get(op['target_id'])
            require(target is not None,'MISSING_TARGET',op['target_id'])
            require(op['expected_source_hash']==target['evidence']['sha256'],'STALE_TARGET',target['id'])
            anchor=op.get('anchor_id');require(anchor in index,'MISSING_ANCHOR',str(anchor))
            require(anchor==target['id'],'AMBIGUOUS_ANCHOR','anchor must identify exact target')
            if op['op']=='remove':
                require(overlay['status']=='approved' and op.get('removal_approval_ref'),'REMOVAL_POLICY','explicit approved policy')
                require(not any(n['parent_id']==target['id'] for n in nodes),'REMOVE_CHILDREN','explicit child operations required')
                nodes.remove(target)
            elif op['op']=='replace':
                require(target['id'] not in replaced,'DUPLICATE_REPLACE',target['id']);replaced.add(target['id'])
                new=copy.deepcopy(op['node']);require((new['id'],new['parent_id'],new['ordinal'])==(target['id'],target['parent_id'],target['ordinal']),'REPLACE_REORDER','identity and location immutable')
                nodes[nodes.index(target)]=new
            elif op['op']=='insert':
                new=copy.deepcopy(op['node']);require(new['id'] not in index,'DUPLICATE_NODE',new['id'])
                pos=op.get('position');require(pos in ('before','after','child-end'),'INSERT_POSITION',str(pos))
                if pos=='child-end':
                    require(target['kind']=='popup','NON_POPUP_PARENT',target['id']);parent=target['id'];ordinal=sum(n['parent_id']==parent for n in nodes)
                else:parent=target['parent_id'];ordinal=target['ordinal']+(pos=='after')
                require(new['parent_id']==parent,'INSERT_PARENT',new['id'])
                new['ordinal']=ordinal
                for n in nodes:
                    if n['parent_id']==parent and n['ordinal']>=ordinal:n['ordinal']+=1
                nodes.append(new)
            else:raise Refusal('OVERLAY_OPERATION',str(op['op']))
            if op['op']=='remove':
                for n in nodes:
                    if n['parent_id']==target['parent_id'] and n['ordinal']>target['ordinal']:n['ordinal']-=1
            validate(nodes,roots,definitions);trail.append(copy.deepcopy(op))
    return nodes,trail

def finalized_symbols(labels,catalog):
    """Finalization is a sparse delta over the base set, never a complete symbol list."""
    require(sha(canonical(labels))==catalog['base_labelset_sha256'],'STALE_DEFINITIONS','base labelset digest')
    known={d['id'] for label in labels['labels'] for d in label['definitions']}
    require(all(d['definition_id'] in known for d in catalog['decisions']),'MISSING_DEFINITION','finalization target')
    excluded={d['definition_id'] for d in catalog['decisions'] if d['action']=='exclude'}
    return {label['symbol'] for label in labels['labels'] if any(d['id'] not in excluded for d in label['definitions'])}
