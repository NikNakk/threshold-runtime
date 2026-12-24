# SPDX-License-Identifier: MIT
"""Read-only client for Threshold XR's package backend.

The app passes its bundled helper location. Standalone developer launches can
use THRESHOLD_PACKAGE_MANAGER or the installed/development Threshold XR helper.
"""
from functools import lru_cache
import importlib.util
import os
from pathlib import Path

DEFAULT_SELECTION = Path.home() / 'Library/Application Support/Threshold XR/selected-launch-stack.json'


def backend_script():
    explicit = os.environ.get('THRESHOLD_PACKAGE_MANAGER')
    candidates = ([Path(explicit).expanduser()] if explicit else [
        Path.home() / 'Library/Application Support/Threshold XR/Tools/PackageManager/threshold_packages.py',
        Path.home() / 'Code/Threshold XR/Sources/ThresholdCore/Resources/PackageManager/threshold_packages.py',
        Path.home() / 'Threshold XR/Sources/ThresholdCore/Resources/PackageManager/threshold_packages.py',
    ])
    for path in candidates:
        if path.is_file() and (path.parent / 'package_store.py').is_file():
            return path.resolve()
    raise ValueError('Threshold XR package backend is unavailable; set THRESHOLD_PACKAGE_MANAGER to its threshold_packages.py helper')


def engine():
    path = backend_script().with_name('package_store.py')
    return _load_engine(str(path))


@lru_cache(maxsize=4)
def _load_engine(path):
    spec = importlib.util.spec_from_file_location('_threshold_xr_package_store', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def effective_stack(value, profile=None):
    if not value or not value.get('package_store'):
        return value
    return engine().effective_stack(value, profile)


def store_lock(root, **kwargs):
    return engine().store_lock(root, **kwargs)
