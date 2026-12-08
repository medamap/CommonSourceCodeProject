"""Exact-tree publication; expected hashes, no symlinks/special/extra nodes, atomic exchange."""
import ctypes,errno,os,shutil,stat,sys,tempfile
from pathlib import Path
from ..canonical import sha,Refusal
from .model import require

def validate_expected(expected):
    from .inputs import relative_key
    import re
    require(isinstance(expected,dict),'EXPECTED_TREE','explicit hash mapping')
    for name,h in expected.items():
        relative_key(name)
        require(isinstance(h,str) and re.fullmatch(r'[0-9a-f]{64}',h),'EXPECTED_HASH',name)
    return expected

def tree_paths(root):
    root=Path(root);parents_safe(root.parent);files={};dirs=set()
    if not root.exists() and not root.is_symlink():return None,set()
    require(stat.S_ISDIR(root.lstat().st_mode),'UNSAFE_TARGET',str(root))
    for parent,subdirs,names in os.walk(root,followlinks=False):
        for name in subdirs+names:
            p=Path(parent)/name;mode=p.lstat().st_mode;rel=p.relative_to(root).as_posix()
            if stat.S_ISDIR(mode):dirs.add(rel)
            else:
                require(stat.S_ISREG(mode),'SPECIAL_NODE',rel);files[rel]=p
    return files,dirs

def directories_for(names):
    return {a.as_posix() for name in names for a in Path(name).parents if a.as_posix()!='.'}

def regular_tree(root):
    from .inputs import safe_bytes
    files,dirs=tree_paths(root)
    if files is None:return None
    require(dirs==directories_for(files),'UNRELATED_DIRECTORY',str(dirs^directories_for(files)))
    return {rel:sha(safe_bytes(path)) for rel,path in files.items()}

def expected_tree_bytes(root,expected):
    """Validate every key/node/directory before opening any existing payload."""
    from .inputs import safe_bytes
    validate_expected(expected);files,dirs=tree_paths(root)
    require(files is not None and set(files)==set(expected),'EXACT_TREE','unrelated or missing file')
    require(dirs==directories_for(expected),'UNRELATED_DIRECTORY','exact directory set')
    payload={rel:safe_bytes(path) for rel,path in files.items()}
    require({rel:sha(raw) for rel,raw in payload.items()}==expected,'STALE_TARGET','expected file hashes')
    return payload

def parents_safe(path):
    for p in [path,*path.parents]:
        if p.exists() or p.is_symlink():require(stat.S_ISDIR(p.lstat().st_mode),'UNSAFE_PARENT',str(p))

def exchange(a,b,exclusive=False):
    libc=ctypes.CDLL(None,use_errno=True)
    if sys.platform=='darwin':r=libc.renameatx_np(-2,os.fsencode(a),-2,os.fsencode(b),4 if exclusive else 2)
    elif sys.platform.startswith('linux') and hasattr(libc,'renameat2'):r=libc.renameat2(-100,os.fsencode(a),-100,os.fsencode(b),1 if exclusive else 2)
    else:raise Refusal('ATOMIC_EXCHANGE_UNSUPPORTED',sys.platform)
    if r:raise Refusal('ATOMIC_EXCHANGE_FAILED',os.strerror(ctypes.get_errno()))

def publish(target,payload,expected,inputs,root,before_recheck=None):
    """inputs: relative repository path -> SHA256; expected None means absent tree."""
    target=Path(target).absolute();root=Path(root);parents_safe(target.parent)
    payload=dict(payload);inputs=dict(inputs)
    if expected is not None:expected=dict(validate_expected(expected))
    from .inputs import relative_key
    require(payload and all(isinstance(v,bytes) for v in payload.values()),'OUTPUT_PATH','regular byte payload required')
    try:
        for name in payload:relative_key(name)
    except Refusal as e:raise Refusal('OUTPUT_PATH',e.detail) from e
    # Existing payloads must be explicitly retained, never overwritten accidentally.
    def check_inputs():
        for name,h in inputs.items():
            from .inputs import safe_bytes
            relative_key(name);p=root/name
            require(sha(safe_bytes(p))==h,'STALE_INPUT',name)
    check_inputs();require(regular_tree(target)==expected,'STALE_TARGET','expected exact file hashes')
    target.parent.mkdir(parents=True,exist_ok=True);lock=target.parent/('.'+target.name+'.menu-lock')
    try:fd=os.open(lock,os.O_CREAT|os.O_EXCL|os.O_WRONLY,0o600)
    except FileExistsError as e:raise Refusal('PUBLISH_LOCK',str(lock)) from e
    staging=None
    try:
        os.close(fd);staging=Path(tempfile.mkdtemp(prefix='.'+target.name+'.menu-stage-',dir=target.parent))
        for name,content in sorted(payload.items()):
            p=staging/name;p.parent.mkdir(parents=True,exist_ok=True)
            with p.open('xb') as f:f.write(content);f.flush();os.fsync(f.fileno())
        if before_recheck:before_recheck()
        check_inputs();require(regular_tree(target)==expected,'STALE_TARGET','changed before atomic publish')
        require(regular_tree(staging)=={k:sha(v) for k,v in payload.items()},'STAGING_HASH','exact payload')
        for p in sorted([staging,*[p for p in staging.rglob('*') if p.is_dir()]],reverse=True):
            f=os.open(p,os.O_RDONLY);os.fsync(f);os.close(f)
        if expected is None:exchange(staging,target,exclusive=True);staging=None
        else:exchange(staging,target)
        f=os.open(target.parent,os.O_RDONLY);os.fsync(f);os.close(f)
        return {k:sha(v) for k,v in payload.items()}
    finally:
        if staging is not None:shutil.rmtree(staging)
        lock.unlink()
