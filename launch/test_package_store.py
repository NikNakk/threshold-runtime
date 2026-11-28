#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compatibility test entry point; package-manager tests live in Threshold XR."""
import runpy
import sys
from package_backend import backend_script

if __name__ == '__main__':
    directory = backend_script().parent
    sys.path.insert(0, str(directory))
    runpy.run_path(str(directory / 'test_package_store.py'), run_name='__main__')
