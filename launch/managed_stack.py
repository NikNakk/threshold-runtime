# SPDX-License-Identifier: MIT
"""Read Threshold XR's shared path/provenance contract; never evaluate shell code."""
import json
import os
from pathlib import Path
from package_backend import DEFAULT_SELECTION, effective_stack

SCHEMA = 'threshold-xr/launch-stack-1'


def load_stack(path=None, environment=None, profile=None):
    env = os.environ if environment is None else environment
    explicit = path or env.get('THRESHOLD_LAUNCH_STACK')
    source = Path(explicit).expanduser() if explicit else DEFAULT_SELECTION
    if not source.exists() and not explicit:
        return None
    try:
        value = json.loads(source.read_text())
        if not isinstance(value, dict) or value.get('schema') != SCHEMA or not isinstance(value.get('id'), str) or not value['id']:
            raise ValueError(f'Unsupported or malformed launch stack: {source}')
        value = effective_stack(value, profile)
    except (OSError, ValueError, KeyError) as error:
        raise ValueError(f'Cannot read launch stack {source}: {error}') from error
    value['_path'] = str(source.resolve())
    return value


def native_selection(stack, guest=None):
    if stack is None:
        return {}, {}
    native = stack.get('native')
    if not isinstance(native, dict) or not isinstance(native.get('components'), dict):
        raise ValueError('Selected stack has no native application configuration')
    components = dict(native['components'])
    guest_components = native.get('guest_components', {})
    if not isinstance(guest_components, dict) or any(not isinstance(v, dict) for v in guest_components.values()):
        raise ValueError('Malformed guest components in launch stack')
    components.update(guest_components.get(guest, {}))
    allowed = {'host', 'zink', 'angle', 'monado_client_manifest', 'xrizer', 'kk_icd', 'openxr_loader', 'vulkan_loader'}
    if components.keys() - allowed:
        raise ValueError('Unknown native component in launch stack')
    for name, path in [*components.items(), ('runtime_json', native.get('runtime_json'))]:
        if not isinstance(path, str) or not Path(path).is_absolute():
            raise ValueError(f'Missing or invalid managed native component: {path}')
        valid = Path(path).is_dir() if name in ('zink', 'angle') else Path(path).is_file()
        if not valid:
            raise ValueError(f'Missing or invalid managed native component: {path}')
    if not isinstance(stack.get('monado_build_tag'), str) or not stack['monado_build_tag']:
        raise ValueError('Selected stack has no Monado build tag')
    return components, native


def managed_component_sources(stack, guest, components):
    """Attribute effective paths using the package and live-build selection metadata."""
    if not stack:
        return {}
    root = stack.get('package_store')
    packages = stack.get('packages', {})
    app_payloads = [
        Path(root) / 'packages' / name / packages[name]['id'] / 'payload'
        for name in stack.get('app_package_overrides', {}) if root and name in packages
    ]
    local_builds = stack.get('local_build_overrides', {})
    local_slots = {'host': 'questHost' if guest == 'android' else 'alyxHost',
                   'kk_icd': 'kosmickrisp', 'xrizer': 'xrizer', 'zink': 'zink',
                   'openxr_loader': 'openXRLoader', 'vulkan_loader': 'vulkanLoader'}
    local_paths = {slot: local_builds[key] for slot, key in local_slots.items() if key in local_builds}
    if 'monado' in local_builds:
        local_paths['monado_client_manifest'] = str(
            Path(local_builds['monado']) / 'share/openxr/1/openxr_monado.json')
    sources = {}
    for name, path in components.items():
        if local_paths.get(name) == path:
            sources[name] = 'local_build'
        elif any(Path(path).is_relative_to(payload) for payload in app_payloads):
            sources[name] = 'app_override'
        else:
            sources[name] = 'shared_stack'
    return sources


def resolve_components(profile, stack, managed, *, component_set=None, overrides=None):
    raw = dict(profile['components'])
    sources = dict.fromkeys(raw, 'profile')
    managed_sources = managed_component_sources(stack, profile['guest'], managed)
    requested = profile.get('shared_components', [])
    if not isinstance(requested, list) or any(not isinstance(name, str) for name in requested):
        raise ValueError('shared_components must list component names')
    defaults = json.loads(Path(__file__).with_name('default_components.json').read_text())
    fallback = {**defaults['common'], **defaults.get(profile['guest'], {})}
    for name in requested:
        if name in managed:
            raw[name] = managed[name]
            sources[name] = managed_sources[name]
        elif not stack and name in fallback:
            raw[name] = fallback[name]
            sources[name] = 'default'
        else:
            raise ValueError(f'Selected shared stack does not provide {profile["guest"]}.{name}')
    if 'shared_components' not in profile:
        for name in raw.keys() & managed.keys():
            raw[name] = managed[name]
            sources[name] = managed_sources[name]
    # Explicit developer selections outrank shared defaults and app package pins.
    if component_set:
        sets = profile.get('component_sets', {})
        if component_set not in sets:
            raise ValueError(f'{profile["id"]} has no component set {component_set!r}')
        raw.update(sets[component_set])
        sources.update(dict.fromkeys(sets[component_set], 'component_set'))
    raw.update(overrides or {})
    sources.update(dict.fromkeys(overrides or {}, 'cli_override'))
    return raw, sources
