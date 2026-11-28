# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Independent managed copies, sharing APFS blocks where available."""
import ctypes
import os
from pathlib import Path
import shutil
import sys


def _clone(source, destination):
    if sys.platform != 'darwin':
        return False
    libc = ctypes.CDLL(None, use_errno=True)
    clone = getattr(libc, 'clonefile', None)
    if clone is None:
        return False
    clone.argtypes = (ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint32)
    clone.restype = ctypes.c_int
    return clone(os.fsencode(source), os.fsencode(destination), 0) == 0


def copy_managed(source, destination):
    """Create a new file; never hard-link, overwrite, or depend on the source."""
    source, destination = Path(source), Path(destination)
    if destination.exists() or destination.is_symlink():
        raise FileExistsError(destination)
    if _clone(source, destination):
        return 'clone'
    # Exclusive creation also protects against a destination appearing after clone.
    with source.open('rb') as incoming, destination.open('xb') as outgoing:
        shutil.copyfileobj(incoming, outgoing, length=1 << 20)
    return 'copy'
