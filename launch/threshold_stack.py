#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compatibility entry point; Threshold XR owns the package manager."""
import os
import sys
from package_backend import backend_script


def main(argv=None):
    try:
        script = backend_script()
    except ValueError as error:
        print(f'threshold-stack: {error}', file=sys.stderr)
        return 2
    os.execv(sys.executable, [sys.executable, str(script), *(sys.argv[1:] if argv is None else argv)])


if __name__ == '__main__':
    sys.exit(main())
