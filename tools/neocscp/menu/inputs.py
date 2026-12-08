"""First-read immutable bytes and hashes; reject unsafe nodes before opening."""
import os,stat
from pathlib import Path,PurePosixPath
from ..canonical import Refusal,sha,strict_load
from .model import require

def relative_key(name):
    require(isinstance(name,str) and name and '\\' not in name and '\x00' not in name,'UNSAFE_PATH',str(name))
    p=PurePosixPath(name)
    require(not p.is_absolute() and all(s not in ('','.','..') for s in name.split('/')),'UNSAFE_PATH',name)
    return name

def safe_bytes(path):
    from .transaction import parents_safe
    path=Path(path);parents_safe(path.parent)
    try:
        require(stat.S_ISREG(path.lstat().st_mode),'SPECIAL_NODE',str(path))
        fd=os.open(path,os.O_RDONLY|os.O_NONBLOCK|os.O_NOFOLLOW)
    except OSError as e:raise Refusal('INPUT_UNAVAILABLE',str(path)) from e
    try:
        require(stat.S_ISREG(os.fstat(fd).st_mode),'SPECIAL_NODE',str(path))
        with os.fdopen(fd,'rb',closefd=False) as f:data=f.read()
    finally:os.close(fd)
    return data

class FrozenInputs:
    def __init__(self,root):self.root=Path(root);self.data={};self.hashes={}
    def read(self,name):
        name=relative_key(name)
        if name not in self.data:
            raw=safe_bytes(self.root/name);self.data[name]=raw;self.hashes[name]=sha(raw)
        return self.data[name]
    def json(self,name):return strict_load(self.read(name))
    def check(self):
        for name,h in self.hashes.items():require(sha(safe_bytes(self.root/name))==h,'STALE_INPUT',name)
