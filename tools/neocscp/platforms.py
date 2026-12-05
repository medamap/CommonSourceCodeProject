"""The platform identifiers of the build pipeline (TEM-0242).

The boss fixed the identifiers of the platforms on 2026-12-05 08:42: the value
of ``--platform`` and the prefix of the folder names are exactly these eight:

    windows / mac / old-mac / android / ios / linux / wasm / rasppi-baremetal

The abbreviated form ``rasppi-bm`` is not used.  Only the mac port builds in
this driver today; the other identifiers are accepted (the folder name and the
ledger carry them) and the build stage reports them as not buildable here.
"""

from __future__ import annotations

from datetime import datetime
from typing import Optional

#: The platform identifiers, in the order the boss listed them.
PLATFORMS = (
    "windows",
    "mac",
    "old-mac",
    "android",
    "ios",
    "linux",
    "wasm",
    "rasppi-baremetal",
)

#: The platforms this driver can build (the Mac port).
BUILDABLE_PLATFORMS = ("mac",)


def is_platform(value: str) -> bool:
    """True when `value` is one of the eight platform identifiers."""
    return value in PLATFORMS


def is_buildable(value: str) -> bool:
    """True when this driver can build the platform."""
    return value in BUILDABLE_PLATFORMS


def run_stamp(platform: str, when: Optional[datetime] = None) -> str:
    """The name of a run: ``{platform}_{yyyymmdd-hhmmss}``.

    The date and the time are separated by a HYPHEN (boss 2026-12-05 08:37).
    """
    moment = when or datetime.now()
    return f"{platform}_{moment.strftime('%Y%m%d-%H%M%S')}"
