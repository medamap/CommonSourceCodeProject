"""All-branch RC semantic hierarchy over raw byte occurrences (no cpp guessing)."""
import re
from ..canonical import b64,sha,canonical,identity,Refusal,unb64
from .lexer import lines

def evidence(path,data,start,end,oid):
    return dict(path_bytes_base64=b64(path),blob_oid=oid,sha256=sha(data),byte_start=start,byte_end=end,
                line=data.count(b'\n',0,start)+1,occurrence=start,raw_bytes_base64=b64(data[start:end]))

def rid(path,start,kind):
    return identity(kind,[b64(path),start,kind,start])

def string_bytes(raw):
    wide=raw.startswith(b'L"'); s=raw[2:-1] if wide else raw[1:-1]; out=bytearray();i=0
    while i<len(s):
        if s[i:i+2]==b'""': out.append(34);i+=2
        elif s[i]==92:
            i+=1
            if i>=len(s): raise Refusal('LABEL_ESCAPE','trailing backslash')
            esc={ord('n'):10,ord('r'):13,ord('t'):9,ord('a'):7,ord('b'):8,ord('f'):12,ord('v'):11,92:92,34:34,39:39}
            if s[i] in esc: out.append(esc[s[i]]);i+=1
            elif s[i] in b'01234567':
                m=re.match(rb'[0-7]{1,3}',s[i:]);v=int(m[0],8)
                if v>255: raise Refusal('LABEL_ESCAPE','octal wider than byte')
                out.append(v);i+=len(m[0])
            elif s[i]==120:
                m=re.match(rb'x([0-9a-fA-F]+)',s[i:])
                if not m or int(m[1],16)>255: raise Refusal('LABEL_ESCAPE','hex wider than byte')
                out.append(int(m[1],16));i+=len(m[0])
            else: raise Refusal('LABEL_ESCAPE',repr(s[i:i+1]))
        else: out.append(s[i]);i+=1
    return bytes(out),wide

def parse_rc(path,data,oid):
    doc={'schema_version':'menu-ir-v1','path_bytes_base64':b64(path),'source_sha256':sha(data),'blob_oid':oid,
         'raw_bytes_base64':b64(data),'menus':[],'nodes':[],'conditions':[],'environment':[], 'resources':[], 'diagnostics':[]}
    pp=[]; stack=[]; pending=None; menu=None; other_depth=0; other_pending=False
    def diag(code,ts,detail):
        doc['diagnostics'].append({'code':code,'detail':detail,'evidence':evidence(path,data,ts[0].start,ts[-1].end,oid),'menu_id':menu})
    def guards(): return [x['active'] for x in pp]
    for ts in lines(data):
        raw=[t.raw for t in ts]; s=ts[0].start;e=ts[-1].end; g=guards()
        if raw[0]==b'#':
            name=raw[1].decode('ascii') if len(raw)>1 else ''; value=data[ts[2].start:e] if len(ts)>2 else b''
            if name in ('if','ifdef','ifndef','elif','else'):
                prior=[]
                if name in ('elif','else'):
                    if not pp or pp[-1]['else']: raise Refusal('PP_STRUCTURE',str(s))
                    level=pp[-1];prior=level['branches'][:];g=g[:-1]
                cid=rid(path,s,'condition')
                doc['conditions'].append(dict(id=cid,name=name,value_bytes_base64=b64(value),condition_ids=g,branch_prior_ids=prior,evidence=evidence(path,data,s,e,oid)))
                if name in ('if','ifdef','ifndef'): pp.append(dict(active=cid,branches=[cid],**{'else':False}))
                else: level['active']=cid;level['branches'].append(cid);level['else']=name=='else'
            elif name=='endif':
                if not pp: raise Refusal('PP_STRUCTURE',str(s))
                pp.pop()
            else:
                doc['environment'].append(dict(kind=name,expression_bytes_base64=b64(value),condition_ids=g,evidence=evidence(path,data,s,e,oid)))
            continue
        if raw[0]==b'LANGUAGE':
            doc['environment'].append(dict(kind='language',expression_bytes_base64=b64(data[ts[1].start:e]),condition_ids=g,evidence=evidence(path,data,s,e,oid)));continue
        if other_pending or other_depth:
            for r in raw:
                if r in (b'BEGIN',b'{'): other_depth+=1;other_pending=False
                elif r in (b'END',b'}'): other_depth-=1
            continue
        if len(raw)>1 and raw[1] in (b'MENU',b'MENUEX') and menu is None:
            mid=rid(path,s,'menu-resource');menu=mid;pending=mid
            doc['menus'].append(dict(id=mid,resource_expression=raw[0].decode('ascii'),format=raw[1].decode(),flags=[r.decode('ascii') for r in raw[2:] if r not in (b'BEGIN',b'{')],condition_ids=g,evidence=evidence(path,data,s,e,oid)))
            if raw[-1] in (b'BEGIN',b'{'): stack.append(pending);pending=None
            continue
        if menu is None:
            if len(raw)>1 and raw[0] not in (b'BEGIN',b'END'):
                doc['resources'].append(dict(kind=raw[1].decode('ascii','backslashreplace'),condition_ids=g,evidence=evidence(path,data,s,e,oid)))
                if raw[1] in (b'TEXTINCLUDE',b'ACCELERATORS',b'DIALOG',b'DIALOGEX',b'RCDATA',b'VERSIONINFO',b'STRINGTABLE'):
                    other_pending=True
            continue
        if raw[0] in (b'BEGIN',b'{'):
            if pending is None: diag('UNEXPECTED_BEGIN',ts,'unbound block')
            else: stack.append(pending);pending=None
            continue
        if raw[0] in (b'END',b'}'):
            if not stack: diag('UNEXPECTED_END',ts,'unbound block')
            else: stack.pop()
            if not stack: menu=None
            continue
        if raw[0] not in (b'POPUP',b'MENUITEM'):
            diag('UNSUPPORTED_MENU_SYNTAX',ts,'原文を保持し、このmenuの昇格を拒否');continue
        kind='popup' if raw[0]==b'POPUP' else 'command';label=None;label_raw=None;command=None;fields=[];decoded=None;decode_evidence='none'
        if len(raw)>1 and raw[1]==b'SEPARATOR': kind='separator';fields=[r.decode('ascii') for r in raw[2:]]
        elif len(ts)>1 and ts[1].kind=='string':
            label_raw=b64(ts[1].raw)
            try:
                label,wide=string_bytes(ts[1].raw)
                if all(c<128 for c in label): decoded=label.decode('ascii');decode_evidence='ASCII-byte-equivalent; authoring environment not inferred'
                else: decode_evidence='requires explicit authoring code_page profile'
            except Refusal as ex: diag(ex.code,ts,ex.detail)
            rest=ts[2:]
            if rest and rest[0].raw==b',':rest=rest[1:]
            chunks=[];chunk=[];depth=0
            for t in rest:
                if t.raw==b',' and depth==0: chunks.append(chunk);chunk=[]
                else:
                    chunk.append(t)
                    if t.raw==b'(':depth+=1
                    elif t.raw==b')':depth-=1
            if chunk:chunks.append(chunk)
            fields=[data[c[0].start:c[-1].end].decode('ascii') if c else '' for c in chunks]
            if kind=='command':
                if not fields or not fields[0]:diag('MISSING_COMMAND',ts,'command expression missing')
                else:command=fields.pop(0)
        else: diag('UNSUPPORTED_LABEL',ts,'label literal required')
        nid=rid(path,s,'menu-'+kind);parent=stack[-1] if stack else menu
        n=dict(id=nid,parent_id=parent,ordinal=sum(n['parent_id']==parent for n in doc['nodes']),kind=kind,
               menu_id=menu,label_raw_base64=label_raw,label_bytes_base64=b64(label) if label is not None else None,
               label_utf8=decoded,decode_evidence=decode_evidence,command_key=command,legacy_value_expression=command,
               flags=fields,condition_ids=g,evidence=evidence(path,data,s,e,oid),
               environment_refs=[x['evidence']['byte_start'] for x in doc['environment'] if x['evidence']['byte_start']<s and x['kind'] in ('language','pragma')])
        doc['nodes'].append(n)
        if kind=='popup': pending=nid
    if pp: raise Refusal('PP_STRUCTURE','unclosed conditional')
    if menu or stack or pending: doc['diagnostics'].append({'code':'UNCLOSED_MENU','menu_id':menu,'detail':'menu block unclosed'})
    return doc
