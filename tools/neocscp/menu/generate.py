"""Reproducible plain symbolic definitions; source facts carry no runtime permission."""
import json,re
from ..canonical import canonical,sha,Refusal
from .model import validate,require

HEADER=b'''#pragma once
#include <array>
#include <cstddef>
#include <string_view>
namespace neo::menu_data {
struct CommandKey { std::string_view value; };
enum class Kind { Popup, Command, Separator };
struct Definition {
  std::string_view id, parent; std::size_t ordinal; Kind kind;
  std::string_view label; CommandKey command;
  std::string_view flags_json, conditions_json, resource;
};
const Definition* begin(); const Definition* end();
} // namespace neo::menu_data
'''

def cstr(s):
    # Fixed-width octal prevents C++ greedy hex escape interpretation.
    return '"'+''.join(chr(c) if 32<=c<127 and c not in (34,92) else '\\%03o'%c for c in s.encode('utf-8'))+'"'

def ordered(nodes,roots):
    out=[]
    def walk(p):
        for n in sorted((n for n in nodes if n['parent_id']==p),key=lambda n:n['ordinal']):out.append(n);walk(n['id'])
    for r in roots:walk(r)
    require(len(out)==len(nodes),'GRAPH_COVERAGE','unreachable node');return out

def row(n,resources):
    require(n['kind']=='separator' or n['label_utf8'] is not None,'ENCODING_PROFILE',n['id'])
    return [n['id'],n['parent_id'],n['ordinal'],n['kind'],n['label_utf8'] or '',n['command_key'] or '',
            canonical(n['flags']).decode().strip(),canonical(n['condition_ids']).decode().strip(),resources[n['menu_id']]]

def render(nodes,menus):
    roots=[m['id'] for m in menus];validate(nodes,roots)
    resources={m['id']:m['resource_expression'] for m in menus};values=[row(n,resources) for n in ordered(nodes,roots)]
    lines=['#include "menu.h"','namespace neo::menu_data {',f'static const std::array<Definition, {len(values)}> definitions = {{{{']
    for v in values:
        a,b,o,k,label,cmd,flags,conds,resource=v
        lines.append('  {'+', '.join([cstr(a),cstr(b),str(o),'Kind::'+k.title(),cstr(label),'{'+cstr(cmd)+'}',cstr(flags),cstr(conds),cstr(resource)])+'},')
    lines+=['}};','const Definition* begin() { return definitions.data(); }','const Definition* end() { return definitions.data()+definitions.size(); }','}']
    return {'src/menu.h':HEADER,'src/menu.cpp':('\n'.join(lines)+'\n').encode('ascii')}

def decode_c(s):
    # Independent decoder used by saved-output oracle, not cstr roundtrip.
    return re.sub(rb'\\([0-7]{3})',lambda m:bytes([int(m[1],8)]),s[1:-1]).decode('utf-8')

def verify_generated(files,nodes,menus):
    data=files['src/menu.cpp'];strpat=rb'"(?:\\[0-7]{3}|[^"\\])*"'
    pat=re.compile(rb'^  \{('+strpat+rb'), ('+strpat+rb'), (\d+), Kind::(Popup|Command|Separator), ('+strpat+rb'), \{('+strpat+rb')\}, ('+strpat+rb'), ('+strpat+rb'), ('+strpat+rb')\},$',re.M)
    got=[]
    for m in pat.finditer(data):got.append([decode_c(m[1]),decode_c(m[2]),int(m[3]),m[4].decode().lower(),*[decode_c(m[i]) for i in range(5,10)]])
    # Expected ordering constructed independently from ordinal paths, not ordered().
    idx={n['id']:n for n in nodes};root_rank={m['id']:i for i,m in enumerate(menus)}
    def location(n):
        path=[n['ordinal']];p=n['parent_id']
        while p in idx:path.insert(0,idx[p]['ordinal']);p=idx[p]['parent_id']
        return [root_rank[p]]+path
    resource={m['id']:m['resource_expression'] for m in menus};expected=[]
    for n in sorted(nodes,key=location):
        expected.append([n['id'],n['parent_id'],n['ordinal'],n['kind'],n['label_utf8'] or '',n['command_key'] or '',json.dumps(n['flags'],separators=(',',':'),ensure_ascii=True),json.dumps(n['condition_ids'],separators=(',',':'),ensure_ascii=True),resource[n['menu_id']]])
    require(got==expected,'GENERATED_SOURCE_EQUALITY','complete ordered definitions, symbolic commands, guards, flags, labels and aliases')
    require(files['src/menu.h']==HEADER,'GENERATED_HEADER','contract version mismatch')
    return len(got)

def promotion_gate(identity,profile,policy,overlays,nodes,root=None):
    require(identity['frontend']=='gui','HEADLESS_NOT_AUTHORIZED','explicit product authorization required')
    require(profile is not None and profile.get('scope')=='production' and profile.get('approval_ref'),'AUTHORING_PROFILE_REQUIRED','RC authoring profile separate from target runtime')
    require(policy is not None,'Q-MENU-01','approved common items, machine-extra adoption, per-command query/invoke policy required')
    require(policy.get('status')=='approved' and policy.get('approval_ref') and policy.get('identity')==identity,'Q-MENU-01','exact product target approval')
    require([o['layer'] for o in overlays]==['machine','neo-common'],'OVERLAY_ORDER','explicit machine and common product overlays required')
    from .authority import product_authority
    from pathlib import Path
    product_authority(identity,profile,policy,overlays,root or Path(__file__).resolve().parents[3])
    require(all(o['status']=='approved' for o in overlays),'FIXTURE_POLICY_FORBIDDEN','product overlay approval')
    keys={n['command_key'] for n in nodes if n['kind']=='command'}
    require(set(policy.get('commands',{}))==keys,'COMMAND_POLICY_COVERAGE','query/invoke coverage')
    for key,p in policy['commands'].items():require(p.get('query') and p.get('invoke') and p.get('evidence_refs'),'COMMAND_POLICY',key)
    require(profile.get('authoring_include_evidence'),'AUTHORING_INCLUDE_PROVIDER','explicit RC include/macro provider evidence required')
    require(policy.get('machine_extra_adoption') is not None,'MACHINE_ADOPTION','Android raw deltas are not approvals')
    return True
