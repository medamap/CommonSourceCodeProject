"""Independent RC oracle: regex scanner + resource/block stack, no producer lexer/parser."""
import re,json,hashlib
from collections import Counter
from ..canonical import unb64,sha,canonical,Refusal

def check(ok,detail):
    if not ok:raise Refusal('INDEPENDENT_MISMATCH',detail)

# A string is indivisible; doubled quotes are RC escapes. Comments retain offsets.
SCAN=re.compile(rb'//[^\n]*|/\*[\s\S]*?\*/|L?"(?:""|\\[\s\S]|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[A-Za-z_]\w*|\d+|[^\s]',re.M)
def oracle(data):
    byline={}
    for m in SCAN.finditer(data):
        if m[0].startswith((b'//',b'/*')):continue
        byline.setdefault(data.count(b'\n',0,m.start()),[]).append(m)
    condition_stack=[];parents=[];waiting=None;active_resource=None;skip=0;skip_pending=False;rows=[];counts={}
    for matches in byline.values():
        words=[m[0] for m in matches];a=words[0];start=matches[0].start();end=matches[-1].end()
        if a==b'#':
            cmd=words[1]
            if cmd in (b'if',b'ifdef',b'ifndef'):condition_stack.append(start)
            elif cmd in (b'elif',b'else'):condition_stack[-1]=start
            elif cmd==b'endif':condition_stack.pop()
            continue
        if skip_pending or skip:
            for w in words:
                if w in (b'BEGIN',b'{'):skip+=1;skip_pending=False
                elif w in (b'END',b'}'):skip-=1
            continue
        if len(words)>1 and words[1] in (b'MENU',b'MENUEX'):
            active_resource=start;waiting=start
            if words[-1] in (b'BEGIN',b'{'):parents.append(waiting);waiting=None
            continue
        if active_resource is None:
            if len(words)>1 and words[1] in (b'TEXTINCLUDE',b'ACCELERATORS',b'DIALOG',b'DIALOGEX',b'RCDATA',b'VERSIONINFO',b'STRINGTABLE'):skip_pending=True
            continue
        if a in (b'BEGIN',b'{'):parents.append(waiting);waiting=None;continue
        if a in (b'END',b'}'):
            parents.pop()
            if not parents:active_resource=None
            continue
        if a not in (b'POPUP',b'MENUITEM'):continue
        kind='popup' if a==b'POPUP' else 'separator' if words[1]==b'SEPARATOR' else 'command'
        label=None if kind=='separator' else words[1]
        rest=matches[2:]
        if rest and rest[0][0]==b',':rest=rest[1:]
        pieces=[];piece=[];depth=0
        for m in rest:
            if m[0]==b',' and not depth:
                pieces.append(data[piece[0].start():piece[-1].end()] if piece else b'');piece=[]
            else:
                piece.append(m)
                if m[0]==b'(':depth+=1
                if m[0]==b')':depth-=1
        if piece:pieces.append(data[piece[0].start():piece[-1].end()])
        cmd=pieces.pop(0) if kind=='command' else None
        parent=parents[-1];ordinal=counts.get(parent,0);counts[parent]=ordinal+1
        rows.append((start,end,parent,ordinal,kind,label,cmd,tuple(pieces),tuple(condition_stack)))
        if kind=='popup':waiting=start
    return rows

def verify_rc(doc,data):
    check(sha(data)==doc['source_sha256'],'source SHA256');check(unb64(doc['raw_bytes_base64'])==data,'raw full coverage')
    if re.fullmatch(r'[0-9a-f]{40}',doc['blob_oid']):check(hashlib.sha1(b'blob '+str(len(data)).encode()+b'\0'+data).hexdigest()==doc['blob_oid'],'Git blob identity')
    id_to_start={x['id']:x['evidence']['byte_start'] for x in doc['nodes']+doc['menus']+doc['conditions']}
    got=[]
    for n in doc['nodes']:
        e=n['evidence'];s=e['byte_start'];end=e['byte_end']
        kind='menu-'+n['kind'];expected_id=kind+':'+sha(canonical([doc['path_bytes_base64'],s,kind,s]))
        check(n['id']==expected_id and n['legacy_value_expression']==n['command_key'],'M2 tuple identity and symbolic expression')
        check(e['path_bytes_base64']==doc['path_bytes_base64'] and e['blob_oid']==doc['blob_oid'] and e['occurrence']==s and e['line']==data.count(b'\n',0,s)+1,'full provenance')
        check(unb64(e['raw_bytes_base64'])==data[s:end] and e['sha256']==sha(data),'node raw span')
        check(n['parent_id'] in id_to_start and all(i in id_to_start for i in n['condition_ids']),'parent/condition references')
        got.append((s,end,id_to_start[n['parent_id']],n['ordinal'],n['kind'],unb64(n['label_raw_base64']) if n['label_raw_base64'] else None,
                    n['command_key'].encode() if n['command_key'] is not None else None,tuple(f.encode() for f in n['flags']),tuple(id_to_start[i] for i in n['condition_ids'])))
    expected=oracle(data)
    check(got==expected,'ordered node/parent/sibling/command/label/flag/guard tuples')
    check(Counter(got)==Counter(expected),'occurrence multiset')
    verify_directive_facts(doc,data)
    lookup_nodes={n['id']:n for n in doc['nodes']}
    for n in doc['nodes']:
        parent=n['parent_id'];seen=set()
        while parent in lookup_nodes:
            check(parent not in seen,'parent cycle');seen.add(parent);parent=lookup_nodes[parent]['parent_id']
        check(n['menu_id']==parent and parent in {m['id'] for m in doc['menus']},'source resource association')
    # Independent label escape decoding for ASCII actual corpus and synthetic traps.
    for n in doc['nodes']:
        if n['label_raw_base64'] is None:continue
        raw=unb64(n['label_raw_base64']);raw=raw[2:-1] if raw.startswith(b'L"') else raw[1:-1]
        raw=raw.replace(b'""',b'"')
        mapping={b'n':b'\n',b'r':b'\r',b't':b'\t',b'a':b'\a',b'b':b'\b',b'f':b'\f',b'v':b'\v',b'"':b'"',b"'":b"'",b'\\':b'\\'}
        def escape(m):
            x=m[1]
            if x.startswith(b'x'):return bytes([int(x[1:],16)])
            if x[:1] in b'01234567':return bytes([int(x,8)])
            return mapping[x]
        try:decoded=re.sub(rb'\\(x[0-9a-fA-F]+|[0-7]{1,3}|.)',escape,raw)
        except (KeyError,ValueError):continue
        check(n['label_bytes_base64'] is not None and decoded==unb64(n['label_bytes_base64']),'label bytes')
        if all(x<128 for x in decoded):check(n['label_utf8']==decoded.decode(),'ASCII label decode')
    return len(expected)

def verify_android(doc,data):
    check(unb64(doc['raw_bytes_base64'])==data and sha(data)==doc['source_sha256'],'Android full source')
    tokens=list(SCAN.finditer(data));expected=[]
    for i,m in enumerate(tokens):
        if m[0]!=b'addNode' or tokens[i+1][0]!=b'(':continue
        depth=0;parts=[];begin=tokens[i+1].end()
        for t in tokens[i+1:]:
            if t[0]==b'(':depth+=1
            elif t[0]==b')':
                depth-=1
                if not depth:parts.append(data[begin:t.start()].strip());end=t.end();break
            elif t[0]==b',' and depth==1:parts.append(data[begin:t.start()].strip());begin=t.end()
        expected.append((m.start(),end,parts))
    got=[(c['evidence']['byte_start'],c['evidence']['byte_end'],[unb64(a) for a in c['arguments_bytes_base64']]) for c in doc['calls']]
    check(got==expected,'Android call argument occurrence equality')
    return len(got)

def verify_directive_facts(doc,data):
    groups={}
    for m in SCAN.finditer(data):
        if not m[0].startswith((b'//',b'/*')):groups.setdefault(data.count(b'\n',0,m.start()),[]).append(m)
    stack=[];conditions=[];environment=[]
    for ms in groups.values():
        words=[m[0] for m in ms];start=ms[0].start();end=ms[-1].end();guards=tuple(x[-1] for x in stack)
        if words[0]==b'#':
            name=words[1].decode();value=data[ms[2].start():end] if len(ms)>2 else b''
            if name in ('if','ifdef','ifndef'):
                conditions.append((start,end,name,value,guards,()));stack.append([start])
            elif name in ('elif','else'):
                conditions.append((start,end,name,value,guards[:-1],tuple(stack[-1])));stack[-1].append(start)
            elif name=='endif':stack.pop()
            else:environment.append((start,end,name,value,guards))
        elif words[0]==b'LANGUAGE':environment.append((start,end,'language',data[ms[1].start():end],guards))
    lookup={c['id']:c['evidence']['byte_start'] for c in doc['conditions']}
    got=[]
    for c in doc['conditions']:
        e=c['evidence'];check(unb64(e['raw_bytes_base64'])==data[e['byte_start']:e['byte_end']],'condition raw evidence')
        got.append((e['byte_start'],e['byte_end'],c['name'],unb64(c['value_bytes_base64']),tuple(lookup[i] for i in c['condition_ids']),tuple(lookup[i] for i in c['branch_prior_ids'])))
    check(got==conditions,'all conditional branches and prior guards')
    got=[]
    for c in doc['environment']:
        e=c['evidence'];check(unb64(e['raw_bytes_base64'])==data[e['byte_start']:e['byte_end']],'environment raw evidence')
        got.append((e['byte_start'],e['byte_end'],c['kind'],unb64(c['expression_bytes_base64']),tuple(lookup[i] for i in c['condition_ids'])))
    check(got==environment,'authoring language/code_page/include/macro facts')
    for n in doc['nodes']:
        expected=[x[0] for x in environment if x[0]<n['evidence']['byte_start'] and x[2] in ('language','pragma')]
        check(n['environment_refs']==expected,'node authoring environment association')
    return len(conditions)+len(environment)
