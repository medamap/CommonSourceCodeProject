"""Literal build->selector->VM and build->RC/menu edges, read-only accepted foundation."""
import re,os
from collections import Counter
from pathlib import PurePosixPath
from ..canonical import unb64,b64,sha,Refusal

def derive(records,rcdocs,ads,m2android):
    index={r['id']:r for r in records};byproject={};dispatch={};bypath={}
    for r in records:
        path=unb64(r['evidence']['path_bytes_base64']);bypath.setdefault(path,[]).append(r)
        if path==b'src/vm/vm.h' and r['kind']=='include':
            cs=[index[c] for c in r['condition_ids'] if index[c]['name']=='ifdef']
            if cs:
                selector=unb64(cs[-1]['value_bytes_base64']).decode('ascii');dispatch.setdefault(selector,[]).append(r)
        if path.startswith(b'vc++2017/') and path.endswith(b'.vcxproj'):
            byproject.setdefault(path,[]).append(r)
    android_byselector={}
    for a in m2android:
        branches=[r for r in bypath.get(b'androidstudio/app/src/main/cpp/CMakeLists.txt',[]) if r['kind']=='cmake-command' and r['name'] in ('if','elseif') and unb64(r['value_bytes_base64']).strip().decode()==a['selector']]
        literal_flags=set()
        for branch in branches:
            for r in bypath.get(b'androidstudio/app/src/main/cpp/CMakeLists.txt',[]):
                if r['kind']=='cmake-argument' and branch['id'] in r['condition_ids']:
                    literal_flags.update(m.decode() for m in re.findall(rb'-D([A-Za-z_]\w*)',unb64(r['value_bytes_base64'])))
        for selector in sorted(literal_flags & set(dispatch)):android_byselector.setdefault(selector,[]).append(a)
    rcindex={d['path_bytes_base64']:d for d in rcdocs};adindex={d['path_bytes_base64']:d for d in ads};bindings=[];deltas=[]
    for path,rows in sorted(byproject.items()):
        definitions={}
        for r in rows:
            if r['kind']=='xml-text' and r['name']=='PreprocessorDefinitions':
                for name in unb64(r['value_bytes_base64']).decode().split(';'):
                    name=name.strip().split('=',1)[0]
                    if name in dispatch:definitions.setdefault(name,[]).append(r['id'])
        rc=[r for r in rows if r['kind']=='xml-reference-Include' and r['attributes'].get('item_kind')=='ResourceCompile' and r['target_path_bytes_base64'] in rcindex]
        for selector,eids in sorted(definitions.items()):
            for resource in rc:
                paths=[];refs=[]
                for a in android_byselector.get(selector,[]):
                    fragment=a['fragment']['path'].encode()
                    for r in bypath.get(fragment,[]):
                        if r.get('target_path_bytes_base64') in adindex:
                            paths.append(r['target_path_bytes_base64']);refs.append(r['id'])
                row={'machine_build_id':PurePosixPath(path.decode()).stem,'project_path_bytes_base64':b64(path),'selector':selector,'selector_declaration_ids':eids,'dispatch_ids':[r['id'] for r in dispatch[selector]],'vm_headers':[r['target_path_bytes_base64'] for r in dispatch[selector]],'rc_path_bytes_base64':resource['target_path_bytes_base64'],'rc_reference_id':resource['id'],'android_paths_bytes_base64':sorted(set(paths)),'android_reference_ids':refs,'status':'literal-syntax-only; runtime/profile/adoption unresolved'}
                bindings.append(row)
                rccommands=Counter(n['command_key'] for n in rcindex[row['rc_path_bytes_base64']]['nodes'] if n['kind']=='command')
                for p in sorted(set(paths)):
                    androidcommands=Counter()
                    for c in adindex[p]['calls']:
                        args=[unb64(x) for x in c['arguments_bytes_base64']]
                        if len(args)>3 and args[2]==b'Property':androidcommands[args[3].decode('ascii')]+=1
                    deltas.append({'machine_build_id':row['machine_build_id'],'selector':selector,'rc_path_bytes_base64':row['rc_path_bytes_base64'],'android_path_bytes_base64':p,'rc_command_occurrences':dict(sorted(rccommands.items())),'android_raw_property_expressions':dict(sorted(androidcommands.items())),'android_only_expression_occurrences':dict(sorted((androidcommands-rccommands).items())),'rc_only_expression_occurrences':dict(sorted((rccommands-androidcommands).items())),'interpretation':'lexical candidate delta only; Android loop expressions are not expanded or adopted; RC separators/guards remain in source IR','adoption':'pending-Q-MENU-01'})
    return bindings,deltas

def verify_literal_bindings(root,bindings):
    """Independent XML parser + raw VM directive scan verifies all project tuples."""
    from xml.etree import ElementTree
    import posixpath
    from .oracle import check
    vm=(root/'src/vm/vm.h').read_bytes();dispatch={};stack=[]
    for line in vm.splitlines():
        m=re.match(rb'\s*#\s*(ifdef|ifndef|if|endif|include|elif|else)\b(.*)',line)
        if not m:continue
        name,value=m[1],m[2].strip()
        if name in (b'ifdef',b'ifndef',b'if'):stack.append((name,value))
        elif name==b'endif':stack.pop()
        elif name in (b'elif',b'else'):stack[-1]=(name,value)
        elif name==b'include':
            inc=re.fullmatch(rb'"([^"\n]+)"',value)
            selectors=[s for kind,s in stack if kind==b'ifdef']
            if inc and selectors:dispatch.setdefault(selectors[-1].decode(),[]).append(b64(b'src/vm/'+inc[1]))
    expected=set()
    for p in sorted((root/'vc++2017').glob('*.vcxproj')):
        tree=ElementTree.fromstring(p.read_bytes());defines=set();rc=[]
        for node in tree.iter():
            kind=node.tag.rsplit('}',1)[-1]
            if kind=='PreprocessorDefinitions':defines.update(x.strip().split('=',1)[0] for x in (node.text or '').split(';'))
            if kind=='ResourceCompile' and node.get('Include','').lower().endswith('.rc'):
                path=posixpath.normpath('vc++2017/'+node.get('Include').replace('\\','/'));rc.append(b64(path.encode()))
        for selector in defines & set(dispatch):
            for path in rc:expected.add((p.stem,selector,path,tuple(dispatch[selector])))
    got={(b['machine_build_id'],b['selector'],b['rc_path_bytes_base64'],tuple(b['vm_headers'])) for b in bindings}
    check(len(got)==len(bindings) and got==expected,'complete independent literal XML/VM/RC bindings')
    return len(got)
