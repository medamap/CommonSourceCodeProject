"""Shared helpers of the runner tests.

All temporary files of the tests stay inside the checkout.
"""

from __future__ import annotations

import os
import tempfile

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
PACKAGE_DIR = os.path.dirname(TESTS_DIR)
REPO_ROOT = os.path.dirname(os.path.dirname(PACKAGE_DIR))
TMP_ROOT = os.path.join(TESTS_DIR, ".tmp")


def make_temp_dir(prefix: str = "smoke-") -> str:
    """Creates a temporary directory inside the checkout."""
    os.makedirs(TMP_ROOT, exist_ok=True)
    return tempfile.mkdtemp(dir=TMP_ROOT, prefix=prefix)


def remove_temp_dir(path: str) -> None:
    import shutil

    shutil.rmtree(path, ignore_errors=True)
