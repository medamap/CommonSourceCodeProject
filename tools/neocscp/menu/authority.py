"""Pinned authority verification. No Q-MENU-01 ruling is currently recognized."""
from pathlib import Path
from ..canonical import sha,canonical
from .inputs import relative_key,safe_bytes
from .model import require

# Only a real auditor/operator ruling can supply a pinned path/hash/target entry.
# Product callers cannot provide/extend this trust store through policy JSON.
RECOGNIZED_Q_MENU_AUTHORITIES = {}

def checked_binding(binding,identity,recognized,root):
    require(isinstance(binding,dict) and set(binding)=={'path','sha256'},'Q-MENU-01','認識済み監査裁定のpath/hashが必要')
    path=relative_key(binding['path']);entry=recognized.get(path)
    require(entry is not None and binding['sha256']==entry['sha256'],'Q-MENU-01','未認識の承認根拠')
    require(identity in entry['targets'],'AUTHORITY_TARGET','承認のtarget範囲外')
    raw=safe_bytes(Path(root)/path)
    require(sha(raw)==entry['sha256'],'STALE_AUTHORITY',path)
    return {path:entry['sha256']},entry

def product_authority(identity,profile,policy,overlays,root):
    inputs,entry=checked_binding(policy.get('authority'),identity,RECOGNIZED_Q_MENU_AUTHORITIES,root)
    # A recognized document must pin the actual policy/profile/ordered overlay content.
    require(sha(canonical(policy)) in entry['policy_digests'],'AUTHORITY_POLICY','裁定とpolicy内容が不一致')
    require(sha(canonical(profile)) in entry['profile_digests'],'AUTHORITY_PROFILE','裁定とauthoring profileが不一致')
    require(sha(canonical(overlays)) in entry['overlay_digests'],'AUTHORITY_OVERLAYS','裁定とoverlay内容が不一致')
    return inputs
