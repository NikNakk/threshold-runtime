# SPDX-License-Identifier: MIT
"""Read the path/provenance contract exported by Threshold XR; never evaluate shell code."""
import json
import os
from pathlib import Path

SCHEMA = 'threshold-xr/launch-stack-1'


def load_stack(path=None, environment=None):
    env = os.environ if environment is None else environment
    explicit = path or env.get('THRESHOLD_LAUNCH_STACK')
    source = Path(explicit).expanduser() if explicit else Path.home() / 'Library/Application Support/Threshold XR/selected-launch-stack.json'
    if not source.exists() and not explicit:
        return None
    try:
        value = json.loads(source.read_text())
    except (OSError, ValueError) as error:
        raise ValueError(f'Cannot read launch stack {source}: {error}') from error
    if not isinstance(value, dict) or value.get('schema') != SCHEMA or not isinstance(value.get('id'), str) or not value['id']:
        raise ValueError(f'Unsupported or malformed launch stack: {source}')
    value['_path'] = str(source.resolve())
    return value


def native_selection(stack):
    if stack is None:
        return {}, {}
    native = stack.get('native')
    if not isinstance(native, dict) or not isinstance(native.get('components'), dict):
        raise ValueError('Selected stack has no native application configuration')
    components = native['components']
    if any(key not in ('xrizer', 'kk_icd', 'openxr_loader', 'vulkan_loader') for key in components):
        raise ValueError('Unknown native component in launch stack')
    for path in list(components.values()) + [native.get('runtime_json')]:
        if not isinstance(path, str) or not Path(path).is_absolute() or not Path(path).is_file():
            raise ValueError(f'Missing or invalid managed native component: {path}')
    if not isinstance(stack.get('monado_build_tag'), str) or not stack['monado_build_tag']:
        raise ValueError('Selected stack has no Monado build tag')
    return components, native
