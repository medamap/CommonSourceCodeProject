"""Byte C++ structural facts, not preprocessing/reachability or runtime certification."""
import re,bisect
from .lexer import lex
from .parser import evidence,rid
from ..canonical import b64,sha

def pp_facts(path,data,oid):
    rows=[];conditions=[];stack=[];offset=0;ls=data.splitlines(keepends=True);i=0;macros=[]
    hashes={t.start for t in lex(data) if t.raw==b'#'}
    while i<len(ls):
        start=offset;line=ls[i];offset+=len(line);i+=1;guards=[x['active'] for x in stack]
        if line.lstrip().startswith(b'#') and start+len(line)-len(line.lstrip()) in hashes:
            while line.rstrip(b'\r\n').endswith(b'\\') and i<len(ls):line+=ls[i];offset+=len(ls[i]);i+=1
            norm=re.sub(rb'\\\r?\n',b' ',line).strip();m=re.match(rb'#\s*(\w+)\s*(.*)',norm,re.S)
            if m:
                name=m[1].decode();value=m[2].strip();cid=rid(path,start,'condition')
                if name in ('if','ifdef','ifndef','elif','else'):
                    prior=[]
                    if name in ('elif','else'):
                        level=stack[-1];prior=level['branches'][:];guards=guards[:-1]
                    c={'id':cid,'name':name,'expression_bytes_base64':b64(value),'condition_ids':guards,'branch_prior_ids':prior,'evidence':evidence(path,data,start,offset,oid)};conditions.append(c)
                    if name in ('if','ifdef','ifndef'):stack.append({'active':cid,'branches':[cid]})
                    else:level['active']=cid;level['branches'].append(cid)
                elif name=='endif':stack.pop()
                elif name=='define':
                    macro=re.match(rb'(\w+)\(([^)]*)\)(.*)',value,re.S)
                    if macro:macros.append({'name':macro[1].decode(),'parameters':[x.strip().decode() for x in macro[2].split(b',')],'body_bytes_base64':b64(macro[3].lstrip()),'condition_ids':guards,'evidence':evidence(path,data,start,offset,oid)})
            rows.append((start,offset,guards,True))
        else:rows.append((start,offset,guards,False))
    return rows,conditions,macros

class View:
    def __init__(self,path,data,oid):
        self.path,self.data,self.oid=path,data,oid;self.rows,self.conditions,self.macros=pp_facts(path,data,oid);self.starts=[r[0] for r in self.rows]
        self.tokens=[t for t in lex(data) if t.kind not in ('comment','newline') and not self.row(t.start)[3]]
        self.pairs={};stack=[];self.diagnostics=[]
        for i,t in enumerate(self.tokens):
            if t.raw in (b'(',b'[',b'{'):stack.append(i)
            elif t.raw in (b')',b']',b'}'):
                if stack and self.tokens[stack[-1]].raw=={b')':b'(',b']':b'[',b'}':b'{'}[t.raw]:
                    j=stack.pop();self.pairs[i]=j;self.pairs[j]=i
                else:self.diagnostics.append({'code':'UNPAIRED_DELIMITER','offset':t.start})
        self.diagnostics.extend({'code':'UNCLOSED_DELIMITER','offset':self.tokens[i].start} for i in stack)
        self.blocks=[];self.at_scope=[];scope=[];self.functions=[]
        for i,t in enumerate(self.tokens):
            self.at_scope.append(scope[:])
            if t.raw==b'{':
                kind='block';name=None;header_start=i;params=[]
                if i>0 and self.tokens[i-1].raw==b')' and i-1 in self.pairs:
                    op=self.pairs[i-1];header_start=max(0,op-1);word=self.tokens[header_start].raw.decode('ascii','backslashreplace')
                    if word in ('if','for','while','switch','catch'):kind=word
                    elif self.tokens[header_start].kind=='word':kind='function';name=word;params=[a['text'] for a in self.arguments(op,i-1)]
                elif i>0 and self.tokens[i-1].raw==b'else':kind='else';header_start=i-1
                b={'id':rid(path,t.start,'cpp-scope'),'kind':kind,'name':name,'parent_ids':[self.blocks[x]['id'] for x in scope],'start':t.start,'end':self.tokens[self.pairs[i]].end if i in self.pairs else len(data),'header_start':self.tokens[header_start].start,'header_end':t.start,'parameters':params,'token_index':i}
                self.blocks.append(b);scope.append(len(self.blocks)-1)
                if kind=='function':self.functions.append(b)
            elif t.raw==b'}':
                if scope:scope.pop()
        self.calls=[]
        for i,t in enumerate(self.tokens[:-1]):
            if t.kind!='word' or self.tokens[i+1].raw!=b'(' or i+1 not in self.pairs:continue
            if t.raw in (b'if',b'for',b'while',b'switch',b'catch',b'sizeof',b'alignof',b'static_cast',b'reinterpret_cast',b'const_cast'):continue
            close=self.pairs[i+1];start=t.start
            prefix=data[max(0,start-100):t.end];m=re.search(rb'(?:\b[A-Za-z_]\w*\s*(?:::|->|\.)\s*)*'+re.escape(t.raw)+rb'$',prefix)
            if m:start=t.end-len(m[0])
            scopes=[self.blocks[x] for x in self.at_scope[i]];functions=[x for x in scopes if x['kind']=='function']
            c={'id':rid(path,t.start,'cpp-call'),'name':t.raw.decode(),'callee':data[start:t.end].decode('ascii','backslashreplace'),'start':start,'end':self.tokens[close].end,'token_index':i,'close_index':close,'arguments':self.arguments(i+1,close),'condition_ids':self.row(t.start)[2],'scope_ids':[x['id'] for x in scopes],'function_id':functions[-1]['id'] if functions else None,'evidence':self.ev(start,self.tokens[close].end)}
            self.calls.append(c)
    def row(self,offset):return self.rows[max(0,bisect.bisect_right(self.starts,offset)-1)]
    def ev(self,start,end):return evidence(self.path,self.data,start,end,self.oid)
    def arguments(self,op,close):
        result=[];start=op+1;depth=0
        for i in range(op+1,close):
            r=self.tokens[i].raw
            if r in (b'(',b'[',b'{'):depth+=1
            elif r in (b')',b']',b'}'):depth-=1
            elif r==b',' and depth==0:
                if start<i:result.append(self.arg(start,i))
                else:result.append({'text':'','start':self.tokens[i].start,'end':self.tokens[i].start})
                start=i+1
        if start<close:result.append(self.arg(start,close))
        return result
    def arg(self,start,end):
        a,b=self.tokens[start].start,self.tokens[end-1].end
        return {'text':self.data[a:b].decode('utf-8','backslashreplace'),'start':a,'end':b}
    def contexts(self,offset):
        return [{'kind':b['kind'],'expression_bytes_base64':b64(self.data[b['header_start']:b['header_end']]),'evidence':self.ev(b['header_start'],b['header_end'])} for b in self.blocks if b['kind'] in ('if','else','for','while','switch') and b['start']<offset<b['end']]
    def case_groups(self,body_start,body_end):
        """Cases of one switch/template; nested switch cases stay with their own scope."""
        ts=self.tokens;labels=[];depth=0
        for i,t in enumerate(ts):
            if not body_start<=t.start<body_end:continue
            if t.raw==b'{':depth+=1
            elif t.raw==b'}':depth-=1
            if t.raw in (b'case',b'default') and depth==0:
                j=i+1;nest=0
                while j<len(ts):
                    if ts[j].raw in (b'(',b'['):nest+=1
                    if ts[j].raw in (b')',b']'):nest-=1
                    if ts[j].raw==b':' and not nest:break
                    j+=1
                if j<len(ts):labels.append({'expression':self.data[ts[i+1].start:ts[j].start].strip().decode('ascii','backslashreplace') if t.raw==b'case' else 'default','evidence':self.ev(t.start,ts[j].end),'condition_ids':self.row(t.start)[2],'i':i,'j':j,'body_start':ts[j].end})
        groups=[];pending=[]
        for k,label in enumerate(labels):
            pending.append(label);next_i=labels[k+1]['i'] if k+1<len(labels) else None
            if next_i is not None and next_i==label['j']+1:continue
            end=ts[next_i].start if next_i is not None else body_end
            groups.append({'labels':[{x:v for x,v in l.items() if x not in ('i','j','body_start')} for l in pending],'start':label['body_start'],'end':end,'body_evidence':self.ev(label['body_start'],end)})
            pending=[]
        return groups
