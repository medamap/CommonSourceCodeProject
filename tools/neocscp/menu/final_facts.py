"""Conservative proof boundaries and fixed decision inputs for review proposals."""
import re
from .lexer import lex
from ..canonical import unb64
Q2='datastore/m4/TEM-0049/adjudication-mint-20261122.md'
DECISIONS=[Q2,'datastore/m4/TEM-0027/adjudication-Q-MENU-01-supplement-20261123.md','datastore/m4/TEM-0027/boss-debugger-control-plane-decision-20261123.md','datastore/m4/TEM-0027/operator-current-status-20261123.json']

def loop_obstacle(view,block,var):
    ts=[t for t in view.tokens if block['start']<t.start<block['end']-1]
    if any(t.raw in (b'break',b'continue',b'return',b'goto',b'throw',b'if',b'while',b'do',b'switch',b'try',b'catch') for t in ts):return 'body has unanalysed conditional/control transfer'
    body=view.data[block['start']+1:block['end']-1]
    if re.search(rb'&\s*'+re.escape(var)+rb'\b|\b'+re.escape(var)+rb'\s*(?:=(?!=)|\+=|-=|\*=|/=|%=|&=|\|=|\^=|<<=|>>=|\+\+|--)|(?:\+\+|--)\s*\b'+re.escape(var)+rb'\b',body):return 'induction write/reference/alias not proven safe'
    calls=[c for c in view.calls if block['start']<c['start']<block['end']]
    if any(c['callee'] not in ('addNode','std::to_string') for c in calls):return 'unknown body call may affect loop control/induction'
    residue=bytearray(body)
    for c in calls:
        left=max(c['start'],block['start']+1)-block['start']-1;right=min(c['end'],block['end']-1)-block['start']-1
        residue[left:right]=b' '*max(0,right-left)
    for nested in view.blocks:
        if nested['kind']=='for' and block['start']<nested['header_start']<block['end']:
            left=nested['header_start']-block['start']-1;right=nested['header_end']-block['start']-1;residue[left:right]=b' '*(right-left)
    leftover=b' '.join(t.raw for t in lex(bytes(residue)) if t.kind not in ('comment','newline'))
    leftover=re.sub(rb'\bint\s+[A-Za-z_]\w*\s*=',b'',leftover)
    if re.sub(rb'[\s{};]',b'',leftover):return 'body statements outside supported menu/value construction not analysed'
    for t in ts:
        if t.raw==var and not any(c['start']<=t.start<c['end'] for c in calls) and not any(b['kind']=='for' and b['header_start']<=t.start<b['header_end'] for b in view.blocks):return 'induction use outside supported menu/value expressions'
    return None

def attach_flow(groups):
    for i,g in enumerate(groups):
        ts=[t.raw for t in lex(unb64(g['body_bytes_base64'])) if t.kind not in ('comment','newline')]
        unsafe=any(x in ts for x in (b'if',b'for',b'while',b'switch',b'goto',b'return',b'throw',b'try',b'catch',b'continue',b'#',b'?'))
        # Only flat statements/calls plus an optional final break are certified here.
        unsafe=unsafe or b'{' in ts or b'}' in ts or (b'break' in ts and ts[-2:]!=[b'break',b';']) or ts.count(b'break')>1
        terminal=not unsafe and ts[-2:]==[b'break',b';']
        successor=groups[i+1] if i+1<len(groups) else None
        same=successor is not None and g['dispatch_scope']==successor['dispatch_scope']
        reason='conditional/nested/preprocessor/transfer control not resolved; raw actions are partial evidence' if unsafe else None
        if not terminal and not unsafe and not same:reason='fallthrough across dispatch/macro boundary not resolved'
        g['flow']={'status':'unresolved' if reason else 'terminal-break' if terminal else 'linear-fallthrough','next_group_id':successor['id'] if same and not unsafe and not terminal else None,'unresolved_reason':reason,'source_refs':g['source_refs'],'scope':'local case flow only; calls/overloads/runtime effects remain source evidence'}
    for g in groups:
        chain=[];cur=g;seen=set();reason=None
        while cur:
            if cur['id'] in seen:reason='flow cycle';break
            seen.add(cur['id']);chain.append(cur['id'])
            if cur['flow']['unresolved_reason']:reason=cur['flow']['unresolved_reason'];break
            nxt=cur['flow']['next_group_id'];cur=next((x for x in groups if x['id']==nxt),None) if nxt else None
        g['invoke_chain']={'group_ids':chain,'unresolved_reason':reason}
