# SPDX-License-Identifier: MIT
"""Compatibility import: package ownership moved to Threshold XR.

Runtime code uses the read-only package_backend client. Existing developer tools
can continue importing this facade while migrating to threshold-packages.
"""
from package_backend import engine


def __getattr__(name):
    return getattr(engine(), name)
