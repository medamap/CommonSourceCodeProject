"""Byte lexer: no decoding, comments and strings are indivisible tokens."""
from dataclasses import dataclass
from ..canonical import Refusal

@dataclass(frozen=True)
class Token:
    kind: str
    raw: bytes
    start: int
    end: int

def lex(data):
    out=[]; i=0
    while i<len(data):
        s=i; c=data[i]
        if c in b' \t\r\v\f':
            i+=1; continue
        if c==10:
            i+=1; out.append(Token('newline',data[s:i],s,i)); continue
        if data[i:i+2] in (b'//',b'/*'):
            if data[i:i+2]==b'//':
                j=data.find(b'\n',i+2); i=len(data) if j<0 else j
            else:
                j=data.find(b'*/',i+2)
                if j<0: raise Refusal('LEX',f'unclosed comment at {s}')
                i=j+2
            out.append(Token('comment',data[s:i],s,i)); continue
        if c in (34,39) or data[i:i+2]==b'L"':
            if c==76: i+=1; c=34
            i+=1
            while i<len(data):
                if data[i]==92: i+=2
                elif data[i]==c:
                    if c==34 and data[i:i+2]==b'""': i+=2
                    else: i+=1; break
                else: i+=1
            else: raise Refusal('LEX',f'unclosed string at {s}')
            out.append(Token('string',data[s:i],s,i));continue
        if 65<=c<=90 or 97<=c<=122 or c==95:
            i+=1
            while i<len(data) and (data[i:i+1].isalnum() or data[i]==95): i+=1
            kind='word'
        elif 48<=c<=57:
            i+=1
            while i<len(data) and data[i:i+1].isalnum(): i+=1
            kind='number'
        else: i+=1; kind='punct'
        out.append(Token(kind,data[s:i],s,i))
    return out

def lines(data):
    """Token statements by physical line; comments cannot supply grammar tokens."""
    groups={}
    for t in lex(data):
        if t.kind not in ('comment','newline'):
            line=data.count(b'\n',0,t.start)
            groups.setdefault(line,[]).append(t)
    return list(groups.values())
