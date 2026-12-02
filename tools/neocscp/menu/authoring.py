"""Actual provider closure and conservative, program-point RC macro derivation.

An unresolved include invalidates prior macro knowledge. Later unconditional
source definitions/undefinitions can establish individual facts again. No stub,
SDK default or target-runtime macro is supplied by this module.
"""
import copy,posixpath,re
from pathlib import PurePosixPath
from ..canonical import b64,unb64,sha,canonical,Refusal
from .inputs import FrozenInputs,relative_key
from .lexer import lines
from .parser import evidence,parse_rc
from .model import condition_states,require

QUERIES=('AFX_RESOURCE_DLL','AFX_TARG_ENU','AFX_TARG_JPN','_WIN32','APSTUDIO_INVOKED','APSTUDIO_READONLY_SYMBOLS','IDC_STATIC')

def tri_and(a,b):return False if False in (a,b) else None if None in (a,b) else True
def tri_or(a,b):return True if True in (a,b) else None if None in (a,b) else False

def measured_predefines(raw):
    """Consume the entire actual compiler -dM table, never manufacture missing flags."""
    values={}
    for line in raw.splitlines():
        m=re.fullmatch(rb'#define\s+([A-Za-z_]\w*)(.*)',line)
        if m:values[m[1].decode()]={'defined':True,'value':m[2].strip().decode('ascii'),'evidence':'actual compiler predefines SHA256 '+sha(raw)}
    require(values,'EMPTY_COMPILER_PREDEFINES','actual measured table required')
    return values

class Derivation:
    def __init__(self,root,compiler_predefines,include_directories=(),blob_oids=None):
        self.frozen=FrozenInputs(root);self.values=measured_predefines(compiler_predefines)
        self.predefines_sha256=sha(compiler_predefines);self.open_world=False;self.includes=[];self.events=[];self.snapshots=[];self.stack=[];self.blobs=blob_oids or {};self.files={};self.unknown_reasons=[]
        self.include_directories=[relative_key(p) for p in include_directories]
    def fact(self,name):
        if name in self.values:return copy.deepcopy(self.values[name])
        return {'defined':None if self.open_world else False,'value':None,'evidence':self.unknown_reasons[-1] if self.open_world else 'absent from complete measured compiler predefines; no prior source definition'}
    def condition(self,name,value):
        expression=value.decode('ascii').strip()
        if name in ('ifdef','ifndef'):
            v=self.fact(expression)['defined'];return v if name=='ifdef' or v is None else not v
        symbols=set(re.findall(r'[A-Za-z_]\w*',expression)) - {'defined'}
        macros={s:self.fact(s) for s in symbols};fake={'conditions':[{'id':'expression','name':'if','value_bytes_base64':b64(value),'condition_ids':[],'branch_prior_ids':[]}]}
        return condition_states(fake,macros)['expression']
    def assign(self,name,defined,value,active,ev):
        if active is False:return
        new={'defined':defined,'value':value,'evidence':ev};old=self.fact(name)
        if active is None and (old['defined'],old['value'])!=(new['defined'],new['value']):new={'defined':None,'value':None,'evidence':{'reason':'conditional source effect has unresolved applicability','source':ev,'prior':old}}
        self.values[name]=new
    def include(self,path,ts,value,active):
        if active is False:return
        ev=evidence(path.encode(),self.files[path],ts[0].start,ts[-1].end,self.blobs.get(path,'unindexed-provider'))
        q=re.fullmatch(rb'"([^"\n]+)"|<([^>\n]+)>',value.strip());candidates=[];target=None
        if q:
            literal=(q[1] or q[2]).decode('ascii')
            bases=([posixpath.dirname(path)] if q[1] else [])+self.include_directories
            for base in bases:
                candidate=posixpath.normpath(posixpath.join(base,literal))
                try:relative_key(candidate)
                except Refusal:continue
                if candidate not in candidates:candidates.append(candidate)
            for candidate in candidates:
                p=self.frozen.root/candidate
                if p.exists() or p.is_symlink():target=candidate;break
        record={'request_bytes_base64':b64(value),'source_evidence':ev,'active':active,'candidate_paths':candidates,'target':target,'resolution':'resolved-local' if target else 'unresolved-actual-provider'}
        self.includes.append(record)
        if target:self.process(target,active)
        else:
            reason={'code':'UNRESOLVED_AUTHORING_INCLUDE','request_bytes_base64':b64(value),'source_evidence':ev,'search_paths':candidates}
            self.values.clear();self.open_world=True;self.unknown_reasons.append(reason)
    def process(self,path,outer=True):
        require(path not in self.stack,'AUTHORING_INCLUDE_CYCLE',path);raw=self.frozen.read(path);self.files[path]=raw;self.stack.append(path)
        active=outer;levels=[]
        for ts in lines(raw):
            tokens=[t.raw for t in ts];start=ts[0].start;end=ts[-1].end
            if len(tokens)>1 and tokens[1] in (b'MENU',b'MENUEX'):
                self.snapshots.append({'source_path':path,'byte_start':start,'source_sha256':sha(raw),'active':active,'macros':{n:self.fact(n) for n in QUERIES}})
            if tokens[0]!=b'#':continue
            name=tokens[1].decode('ascii') if len(tokens)>1 else '';value=raw[ts[2].start:end] if len(ts)>2 else b''
            ev=evidence(path.encode(),raw,start,end,self.blobs.get(path,'unindexed-provider'))
            self.events.append({'directive':name,'expression_bytes_base64':b64(value),'active':active,'evidence':ev})
            if name in ('if','ifdef','ifndef'):
                v=self.condition(name,value);levels.append({'parent':active,'seen':v});active=tri_and(active,v)
            elif name=='elif':
                require(bool(levels),'AUTHORING_PP_STRUCTURE',path);level=levels[-1];v=self.condition('if',value);prior=level['seen'];active=tri_and(level['parent'],tri_and(None if prior is None else not prior,v));level['seen']=tri_or(prior,v)
            elif name=='else':
                require(bool(levels),'AUTHORING_PP_STRUCTURE',path);level=levels[-1];active=tri_and(level['parent'],None if level['seen'] is None else not level['seen']);level['seen']=True
            elif name=='endif':
                require(bool(levels),'AUTHORING_PP_STRUCTURE',path);active=levels.pop()['parent']
            elif name=='include':self.include(path,ts,value,active)
            elif name=='define':
                m=re.match(rb'([A-Za-z_]\w*)(.*)',value,re.S);require(m is not None,'AUTHORING_DEFINE',path)
                self.assign(m[1].decode(),True,m[2].strip().decode('ascii'),active,ev)
            elif name=='undef':self.assign(value.decode('ascii').strip(),False,None,active,ev)
        require(not levels,'AUTHORING_PP_STRUCTURE',path);self.stack.pop()
    def result(self,source,identity):
        require(source in self.files,'AUTHORING_SOURCE','source not analyzed')
        points=[p for p in self.snapshots if p['source_path']==source];require(len(points)==1,'AUTHORING_RESOURCE_SELECTION','one observed source menu required')
        point=points[0];closed=not self.unknown_reasons and all(v['defined'] is not None for v in point['macros'].values())
        result={'schema_version':'rc-authoring-derivation-v1','scope':'review-only','identity':identity,'source_path_bytes_base64':b64(source.encode()),'source_sha256':sha(self.files[source]),'compiler_predefines_sha256':self.predefines_sha256,
                'status':'derived-closed-review' if closed else 'derived-partial-provider-unresolved','macro_state_at_menu':point,'provider_includes':self.includes,'provider_events':self.events,'diagnostics':self.unknown_reasons,
                'providers':[{'path_bytes_base64':b64(p.encode()),'blob_oid':self.blobs.get(p),'sha256':sha(raw),'raw_bytes_base64':b64(raw)} for p,raw in sorted(self.files.items())],
                'input_digests':dict(self.frozen.hashes),'product_authorized':False,'runtime_target_macros_adopted':False}
        return result

def projection_profile(derivation,scope='review-only'):
    require(derivation['status']=='derived-closed-review','RC_AUTHORING_PROVIDER_UNRESOLVED','actual provider closure incomplete; unknown is not false')
    require(scope in ('review-only','fixture-only'),'PRODUCT_POLICY_PENDING','derivation cannot authorize product')
    macros={n:{'defined':f['defined'],'value':f['value'],'evidence':canonical(f['evidence']).decode().strip()} for n,f in derivation['macro_state_at_menu']['macros'].items()}
    profile={'kind':'rc-authoring-profile-v1','scope':scope,'source_sha256':derivation['source_sha256'],'macros':macros,'authoring_include_evidence':{str(i):canonical(p).decode().strip() for i,p in enumerate(derivation['provider_includes'])}}
    if not profile['authoring_include_evidence']:profile.pop('authoring_include_evidence')
    return profile
