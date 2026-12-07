"""Compatibility for the decomp tools under the native Windows Python.

The pinned decomp's ``tools/bof3/resolve/manifests.py`` opens manifest files with
``os.O_CLOEXEC`` and ``os.O_NOFOLLOW``, which the MSYS2 MinGW Python does not define.
Windows has no equivalent open flags, so zero keeps the same read-only open.
The Windows CI job loads this file through ``PYTHONPATH``.
"""

import os

for _flag in ("O_CLOEXEC", "O_NOFOLLOW"):
    if not hasattr(os, _flag):
        setattr(os, _flag, 0)
