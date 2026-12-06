"""The platform identifiers of the build pipeline (TEM-0242).

The boss fixed the identifiers of the platforms on 2026-12-05 08:42: the value
of ``--platform`` and the prefix of the folder names are exactly these eight:

    windows / mac / old-mac / android / ios / linux / wasm / rasppi-baremetal

The abbreviated form ``rasppi-bm`` is not used.  Only the mac port builds in
this driver today; the other identifiers are accepted (the folder name and the
ledger carry them) and the build stage reports them as not buildable here.

Two names are derived from the platform and the moment of a run:

  * ``run_stamp``     -- the work directory of a run, with the time:
                        ``{platform}_{yyyymmdd-hhmmss}`` (the runs of one day
                        stay separated from each other);
  * ``artifact_stamp`` -- the artifact folder, with the date only:
                        ``{platform}_{yyyymmdd}`` (TEM-0263).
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
    This is the name of the WORK directory of a run; it keeps the time, because
    the work directory separates the runs of one day from each other.
    """
    moment = when or datetime.now()
    return f"{platform}_{moment.strftime('%Y%m%d-%H%M%S')}"


def artifact_stamp(platform: str, when: Optional[datetime] = None) -> str:
    """The name of the artifact folder: ``{platform}_{yyyymmdd}`` (TEM-0263).

    The time is NOT part of the name any more (boss 2026-12-06 05:56): the
    artifacts of one day and one platform live in one folder, so a rebuild of
    the same day replaces the bundle of the machine in that folder.
    """
    moment = when or datetime.now()
    return f"{platform}_{moment.strftime('%Y%m%d')}"
