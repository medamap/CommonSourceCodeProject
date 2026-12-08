"""The code signing identity of the build (TEM-0283).

The bundles of the BuildBatch were signed ad-hoc (``codesign -s -``), so
macOS saw every code change as a new application and asked for the TCC
permissions again.  A fixed self-signed certificate keeps the identity of
the application across the builds, so the permissions the user gave once
survive the rebuilds.

This module resolves the identity to sign with:

  * the identity the caller asks for (``--sign-identity``), or
  * the default local certificate (``NeoCSCP Local Code Signing``) when it
    is in the keychain, or
  * ad-hoc signing (``-s -``) when there is no such certificate, so a
    machine without the certificate still builds.

The lookup uses ``security find-identity -p codesigning`` WITHOUT the
``-v`` flag on purpose: ``-v`` lists only the TRUSTED identities, and the
self-signed local certificate is by definition not trusted by the system
(it is not chained to a system root).  The untrusted certificate is still
usable by ``codesign``, which is what matters here.
"""

from __future__ import annotations

import os
import subprocess
from pathlib import Path
from typing import Dict, List, Optional

#: The name of the local self-signed certificate of the project.
DEFAULT_IDENTITY_NAME = "NeoCSCP Local Code Signing"

#: The identity that means "ad-hoc" (``codesign -s -``).
ADHOC_IDENTITY = "-"

#: Default path of the dedicated signing keychain (TEM-0283 Supplement 2).
DEFAULT_KEYCHAIN_PATH = (
    Path.home() / "Library" / "Keychains" / "neocscp-signing.keychain-db"
)

#: Default path of the password file for the dedicated signing keychain.
DEFAULT_PASSWORD_FILE = (
    Path.home()
    / "Library"
    / "Application Support"
    / "NeoCSCP"
    / "signing-keychain-password"
)

#: Environment variable overrides (used for testing with substitutes).
ENV_SIGNING_KEYCHAIN = "NEO_CSCP_SIGNING_KEYCHAIN"
ENV_SIGNING_KEYCHAIN_PASSWORD_FILE = "NEO_CSCP_SIGNING_KEYCHAIN_PASSWORD_FILE"
ENV_DEFAULT_IDENTITY_NAME = "NEO_CSCP_DEFAULT_IDENTITY_NAME"


def get_default_identity_name() -> str:
    """Return the default signing identity name (with optional env override)."""
    override = os.environ.get(ENV_DEFAULT_IDENTITY_NAME, "").strip()
    return override if override else DEFAULT_IDENTITY_NAME


def get_signing_keychain_path() -> Path:
    """Return the dedicated signing keychain path (with optional env override)."""
    override = os.environ.get(ENV_SIGNING_KEYCHAIN, "").strip()
    return Path(override).expanduser() if override else DEFAULT_KEYCHAIN_PATH


def get_signing_keychain_password_file() -> Path:
    """Return the signing keychain password file path (with optional env override)."""
    override = os.environ.get(ENV_SIGNING_KEYCHAIN_PASSWORD_FILE, "").strip()
    return Path(override).expanduser() if override else DEFAULT_PASSWORD_FILE


def unlock_signing_keychain(
    keychain_path: Optional[Path] = None,
    password_file: Optional[Path] = None,
) -> Dict[str, object]:
    """Unlock the dedicated signing keychain if both keychain and password file exist.

    TEM-0283 Supplement 2:
      * If either the dedicated keychain or the password file does not exist,
        do nothing (``attempted=False``) so the caller keeps today's behavior.
      * If both exist, read the password file and run
        ``security unlock-keychain -p <password> <keychain>``.
      * NEVER include the password content in any return value, log, or error.
    """
    kc_path = (
        Path(keychain_path).expanduser()
        if keychain_path is not None
        else get_signing_keychain_path()
    )
    pw_path = (
        Path(password_file).expanduser()
        if password_file is not None
        else get_signing_keychain_password_file()
    )
    if not kc_path.is_file() or not pw_path.is_file():
        return {
            "attempted": False,
            "unlocked": False,
        }
    try:
        password = pw_path.read_text(encoding="utf-8").rstrip("\r\n")
    except OSError:
        return {
            "attempted": True,
            "unlocked": False,
            "note": (
                "failed to read the signing keychain password file; "
                "falling back to ad-hoc"
            ),
        }
    proc = _run_security(["unlock-keychain", "-p", password, str(kc_path)])
    if proc.returncode == 0:
        return {
            "attempted": True,
            "unlocked": True,
            "note": "unlocked the signing keychain",
        }
    return {
        "attempted": True,
        "unlocked": False,
        "returncode": proc.returncode,
        "note": (
            "failed to unlock the signing keychain; falling back to ad-hoc"
        ),
    }


def _run_security(args: List[str]) -> subprocess.CompletedProcess:
    return subprocess.run(["security", *args], capture_output=True, text=True)


def list_identities() -> List[Dict[str, str]]:
    """The code signing identities of the keychain.

    Every entry is ``{"sha1": ..., "name": ...}``.  The list holds the
    untrusted identities too (the self-signed local certificate is one).
    """
    proc = _run_security(["find-identity", "-p", "codesigning"])
    if proc.returncode != 0:
        return []
    found: List[Dict[str, str]] = []
    for line in proc.stdout.splitlines():
        # "  1) ABCDEF... \"NeoCSCP Local Code Signing\" (CSSMERR_TP_NOT_TRUSTED)"
        line = line.strip()
        if not line or ")" not in line or '"' not in line:
            continue
        head, _, tail = line.partition(")")
        sha1 = tail.strip().split()[0] if tail.strip() else ""
        name = tail.split('"')[1] if '"' in tail else ""
        if not sha1 or not name:
            continue
        found.append({"sha1": sha1, "name": name})
    return found


def find_identity(name: str) -> Optional[str]:
    """The SHA-1 of the identity called ``name``, or None when there is none.

    The SHA-1 is returned because ``codesign`` takes it unambiguously; the
    common name alone can be ambiguous when two certificates share it.
    """
    for entry in list_identities():
        if entry["name"] == name:
            return entry["sha1"]
    return None


def resolve_sign_identity(
    requested: Optional[str] = None,
) -> Dict[str, object]:
    """Resolve the identity to sign with.

    ``requested`` is the identity the caller asked for.  ``None`` means
    "the default local certificate when it is there, ad-hoc otherwise".

    The result is the ledger record of the decision:

        {
          "requested":  the asked identity (None for the default),
          "identity":   the identity handed to codesign ("-" for ad-hoc),
          "sha1":       the SHA-1 of the identity (None for ad-hoc),
          "mode":       "certificate" or "adhoc",
          "note":       a human readable line for the ledger,
        }

    An explicitly requested identity that is not in the keychain is a
    refusal: the caller asked for a specific signature and the build must
    not silently sign with something else.  ``found`` is False in that
    case and the caller decides what to do.
    """
    if requested:
        sha1 = find_identity(requested)
        if sha1 is None:
            return {
                "requested": requested,
                "identity": None,
                "sha1": None,
                "mode": "missing",
                "found": False,
                "note": (
                    f"the requested signing identity is not in the keychain: "
                    f"{requested}"
                ),
            }
        return {
            "requested": requested,
            "identity": sha1,
            "sha1": sha1,
            "mode": "certificate",
            "found": True,
            "note": f"signed with the requested identity: {requested}",
        }

    default_name = get_default_identity_name()
    sha1 = find_identity(default_name)
    if sha1 is None:
        return {
            "requested": None,
            "identity": ADHOC_IDENTITY,
            "sha1": None,
            "mode": "adhoc",
            "found": False,
            "note": (
                f"the local certificate is not in the keychain: "
                f"{default_name}; the bundles are signed ad-hoc"
            ),
        }
    return {
        "requested": None,
        "identity": sha1,
        "sha1": sha1,
        "mode": "certificate",
        "found": True,
        "note": (
            f"signed with the local certificate: {default_name}"
        ),
    }
