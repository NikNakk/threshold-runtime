# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""threshold-run: start a guest application from its profile on the installed Monado service.

  threshold-run --list [--json]                 profiles and whether their components exist
  threshold-run PROFILE [options] [-- args]     run it (application arguments only after --)
  threshold-run PROFILE --dry-run               print the checks and launch plan

A profile (profiles/<id>.json) describes one application declaratively: its guest type
(linux or android), components, parameters, environment, arguments, the Monado settings it
needs, files to restore and processes it needs. This module does everything generic: checks,
one run folder, session recording, the service's timing traces, signals and timeouts, and a
machine-readable status stream (--status-file, JSON lines). The guest types add only their
host's command line and private files.

Status events, one JSON object per line: {"event": "problems" | "started" | "stopping" |
"exited", "time": ..., ...}. "exited" carries exit_code, signal, stopped_by and crashed.
The exit status is the game's (128+N for signal N), 124 after --timeout, 130 when stopped,
2 when checks fail.
"""
import argparse
from contextlib import ExitStack
from datetime import datetime, timezone
import hashlib
import json
import math
import os
from pathlib import Path
import plistlib
import re
import resource
import shutil
import signal
import subprocess
import sys
import threading
import time
import xml.etree.ElementTree as ET
import zipfile

sys.dont_write_bytecode = True

# Also supports the direct-file import used by the regression suite.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from managed_stack import load_stack, native_selection, resolve_components
from package_backend import store_lock, effective_stack
import android_steam
import save_backup
import steam_install

RUNTIME = Path(__file__).resolve().parents[1]
HOME = Path.home()
SCHEMA = 'threshold-runtime/app-profile-1'
MONADO = HOME / '.local/monado-psvr2'
MONADO_AGENT = HOME / 'Library/LaunchAgents/org.freedesktop.monado.service.plist'
MONADO_LOGS = HOME / 'Library/Logs/Monado'
CRASH_SIGNALS = {signal.SIGSEGV, signal.SIGBUS, signal.SIGILL, signal.SIGABRT, signal.SIGFPE,
                 signal.SIGTRAP, signal.SIGSYS}
FAULT_MARKERS = ('[klepton] fault', 'guest fault')
# Settings that would redirect a guest's host, drivers or runtime; never inherited from the caller.
CLEAN_PREFIXES = ('KL_', 'VERANTYX_', 'MVK_CONFIG_', 'XRIZER_', 'KK_', 'MESA_KK_', 'XRT_', 'U_PACING_',
                  'PSVR2_', 'QXR_', 'OXR_')
CLEAN_NAMES = ('VK_ICD_FILENAMES', 'VK_DRIVER_FILES', 'IPC_IGNORE_VERSION', 'MONADO_SERVICE_ENV',
               'XR_RUNTIME_JSON')


def workspace():
    return Path(os.environ.get('THRESHOLD_WORKSPACE', HOME / 'Code/alyx-native')).expanduser().resolve()


def profiles_dir():
    explicit = os.environ.get('THRESHOLD_PROFILES')
    if explicit:
        return Path(explicit).expanduser()
    # Threshold XR's data folder; ThresholdXR (no space) is its earlier name, which the
    # app migrates and leaves as a symlink.
    for folder in ('Threshold XR', 'ThresholdXR'):
        user = HOME / 'Library/Application Support' / folder / 'Profiles'
        if user.is_dir():
            return user
    return RUNTIME / 'profiles'


# --- Profiles ----------------------------------------------------------------
class ProfileError(Exception):
    pass


def load_profile(name, steam=False):
    path = Path(name) if name.endswith('.json') else profiles_dir() / f'{name}.json'
    if not path.is_file() and steam:  # the player's own copy comes first, then the one this runtime came with
        path = next((p for p in (RUNTIME / 'linux' / name / 'profile.json', RUNTIME / f'profiles/{name}.json') if p.is_file()), path)
    try:
        profile = json.loads(path.read_text())
    except FileNotFoundError:
        raise ProfileError(f'no profile {name!r} (looked for {path})') from None
    except json.JSONDecodeError as error:
        raise ProfileError(f'{path}: {error}') from None
    if profile.get('schema') != SCHEMA:
        raise ProfileError(f'{path}: schema must be {SCHEMA!r}')
    for key in ('id', 'title', 'guest', 'components'):
        if key not in profile:
            raise ProfileError(f'{path}: missing {key!r}')
    if profile['guest'] not in GUESTS:
        raise ProfileError(f'{path}: unknown guest {profile["guest"]!r}')
    profile['_path'] = str(path)
    return profile


def list_profiles():
    return [load_profile(str(p)) for p in sorted(profiles_dir().glob('*.json'))]


PLACEHOLDER = re.compile(r'\$\{([a-z_]+(?:\.[A-Za-z0-9_]+)?)(?::-([^}]*))?\}')


def expand(value, scope):
    """Replace ${name} and ${group.key} (with ${env.X:-default}) in strings, lists and dicts."""
    if isinstance(value, list):
        return [expand(v, scope) for v in value]
    if isinstance(value, dict):
        return {k: expand(v, scope) for k, v in value.items()}
    if not isinstance(value, str):
        return value

    def one(match):
        key, default = match.group(1), match.group(2)
        if key.startswith('env.'):
            found = scope['env'].get(key[4:])
            return found if found not in (None, '') else (default or '')
        if key not in scope:
            raise ProfileError(f'unknown placeholder ${{{key}}}')
        return str(scope[key])
    return PLACEHOLDER.sub(one, value)


def parse_parameter(spec, raw):
    kind = spec.get('type', 'string')
    try:
        value = {'int': int, 'float': float, 'string': str}[kind](raw)
    except (KeyError, ValueError):
        raise ProfileError(f'expected {kind}, not {raw!r}') from None
    if 'choices' in spec and value not in spec['choices']:
        raise ProfileError(f'{value!r} is not one of {spec["choices"]}')
    if 'min' in spec and value < spec['min'] or 'max' in spec and value > spec['max']:
        raise ProfileError(f'{value!r} is outside {spec.get("min")}..{spec.get("max")}')
    return value


FOVEATION_STRENGTHS = {
    'default': '0.3,12,27,2',
    'fewer': '0.25,10,22,2',
    'fewest': '0.25,7,18,2',
}
ANDROID_FOVEATION = {
    'foveation': {'choices': ['off', 'fb-high', 'angular']},
    'centre': {'choices': ['tracked', 'fixed']},
    'strength': {'choices': list(FOVEATION_STRENGTHS)},
    'falloff': {'choices': ['smoothstep', 'gaussian-clamped', 'gaussian-floor', 'gaussian-core']},
    'sigma': {'type': 'float', 'min': .25, 'max': 180},
}


def android_foveation_environment(values, env):
    mode = values.get('foveation')
    centre = values.get('centre') or 'tracked'
    strength = values.get('strength')
    falloff = values.get('falloff')
    sigma = values.get('sigma')
    if mode != 'angular' and any(value is not None for value in (strength, falloff, sigma)):
        raise ProfileError('strength, falloff and sigma require --set foveation=angular')
    if mode not in ('angular', 'fb-high') and values.get('centre') is not None:
        raise ProfileError('centre requires --set foveation=angular or --set foveation=fb-high')
    if mode is None:
        return
    env.update(QXR_FOVEATION=mode, QXR_GLES_FOVEATION='1' if mode == 'fb-high' else '0')
    if mode == 'off':
        env.update(KK_METAL_FOVEATION='0', KK_IMPLICIT_FDM='0')
    if mode == 'fb-high':
        env.update(QXR_GLES_FOVEATION_FIXED='1' if centre == 'fixed' else '0', KK_METAL_FOVEATION='1')
    if mode == 'angular':
        falloff = falloff or 'smoothstep'
        if sigma is not None and (not math.isfinite(sigma) or falloff == 'smoothstep'):
            raise ProfileError('sigma must be finite and requires a Gaussian falloff')
        flags = dict.fromkeys(filter(None, env.get('MESA_KK_EXPERIMENTAL', '').split(',')))
        flags.update(custom_border=None, fdm_rate=None)
        env.update(QXR_FOVEATION_CENTRE=centre, QXR_FOVEATION_STRENGTH=FOVEATION_STRENGTHS[strength or 'default'],
                   QXR_FOVEATION_FALLOFF=falloff, KK_METAL_FOVEATION='1',
                   KK_IMPLICIT_FDM='auto', KK_IMPLICIT_SINGLE='1', KK_IMPLICIT_MULTIVIEW='1',
                   MESA_KK_EXPERIMENTAL=','.join(flags))
        if sigma is not None:
            env['QXR_FOVEATION_SIGMA'] = str(sigma)


# --- Monado ------------------------------------------------------------------
TAG = re.compile(rb'v\d+\.\d+\.\d+(?:-\d+-g[0-9a-f]+)?(?:-dirty)?(?=\0)')


def embedded_tag(path):
    match = TAG.search(Path(path).read_bytes())
    return match.group().decode() if match else None


def running(name):
    # -a: pgrep leaves out its own ancestors otherwise, and Steam is one when its Play button starts us.
    return subprocess.run(['/usr/bin/pgrep', '-a', '-x', name], capture_output=True).returncode == 0


def monado_ipc_dir(env):
    """Where Monado's client finds the service socket, before a guest redirects XDG_CACHE_HOME."""
    if env.get('XDG_RUNTIME_DIR'):
        return env['XDG_RUNTIME_DIR']
    if env.get('XDG_CACHE_HOME'):
        return env['XDG_CACHE_HOME'] + '/monado'
    return str(HOME / 'Library/Caches/monado')


def monado_services():
    """(pid, executable) for each running monado-service."""
    found = []
    for pid in subprocess.run(['/usr/bin/pgrep', '-x', 'monado-service'], capture_output=True, text=True).stdout.split():
        path = subprocess.run(['/bin/ps', '-o', 'comm=', '-p', pid], capture_output=True, text=True).stdout.strip()
        if path:
            found.append((pid, path))
    return found


def service_requirements(profile, scope, native):
    """Match the service to its shared driver, independent of client-only overrides."""
    required = dict(profile.get('monado', {}).get('requires', {}))
    # Older saved profiles predate shared service inputs. Only substitute the
    # original workspace default. Keep custom paths and unmanaged setups intact.
    legacy = '${workspace}/build/kk-integration/src/kosmickrisp/vulkan/kosmickrisp_mesa_devenv_icd.aarch64.json'
    if (required.get('VK_DRIVER_FILES') == legacy and 'kk_icd' in profile.get('shared_components', [])
            and native.get('components', {}).get('kk_icd')):
        required['VK_DRIVER_FILES'] = native['components']['kk_icd']
    return expand(required, scope)


def check_installed_monado(profile, problems, facts):
    prefix = MONADO
    try:
        agent = plistlib.loads(MONADO_AGENT.read_bytes())
        executable = agent.get('Program') or next(iter(agent.get('ProgramArguments', [])), None)
        if executable:
            prefix = Path(executable).resolve().parent.parent
    except (OSError, ValueError, plistlib.InvalidFileException):
        pass
    runtime_json = prefix / 'share/openxr/1/openxr_monado.json'
    service = prefix / 'bin/monado-service'
    if not (runtime_json.is_file() and service.is_file() and MONADO_AGENT.is_file()):
        problems.append(f'no installed Monado service in {MONADO} ({MONADO_AGENT.name})')
        return
    runtime = (runtime_json.parent / json.loads(runtime_json.read_text())['runtime']['library_path']).resolve()
    facts.update(service_tag=embedded_tag(service), runtime_tag=embedded_tag(runtime), runtime=str(runtime),
                 runtime_json=str(runtime_json), service_executable=str(service.resolve()), service_sha256=sha256(service))
    if not facts['service_tag'] or facts['service_tag'] != facts['runtime_tag']:
        problems.append(f"installed Monado service {facts['service_tag']} and runtime {facts['runtime_tag']} "
                        'differ; reinstall them together')
    service_env = plistlib.loads(MONADO_AGENT.read_bytes()).get('EnvironmentVariables', {})
    facts['service_env'] = service_env
    for key, value in profile['_monado_requires'].items():
        if service_env.get(key) != value:
            problems.append(f'installed service has {key}={service_env.get(key, "(unset)")}; '
                            f'{profile["title"]} needs {value}')
    for pid, path in monado_services():
        if Path(path).resolve() != service.resolve():
            problems.append(f'another Monado service holds the headset: {pid} {path}')


def link_service_traces(out, started, ended):
    """Hard-link the service's timing CSVs written during the run into it."""
    timing = MONADO_LOGS / 'timing'
    if not timing.is_dir():
        return []
    pids = {p.name.split('_')[2] for p in timing.glob('monado_psvr2_*_*.csv')
            if p.stat().st_mtime >= started and p.stat().st_birthtime <= ended}
    linked = []
    for pid in sorted(pids):
        for path in timing.glob(f'monado_psvr2_{pid}_*.csv'):
            target = out / 'monado-timing' / path.name
            target.parent.mkdir(exist_ok=True)
            try:
                os.link(path, target)
            except OSError:
                target.symlink_to(path)
            linked.append(path.name)
    return linked


def copy_service_log(out, offset):
    log = MONADO_LOGS / 'monado-service.err.log'
    if offset is None or not log.is_file() or log.stat().st_size < offset:
        return False
    with log.open('rb') as source, (out / 'monado-service.log').open('wb') as target:
        source.seek(offset)
        shutil.copyfileobj(source, target)
    return True


# --- Guests ------------------------------------------------------------------

def expand_section(raw, scope, name, path_keys):
    """Expand a guest section: its path keys first (published as ${name.key}), then the rest.
    Arguments are left for build_plan, which expands them once parameters are known."""
    section = {k: expand(raw[k], scope) for k in path_keys if k in raw}
    scope.update({f'{name}.{k}': v for k, v in section.items()})
    for key, value in raw.items():
        if key not in section:
            section[key] = value if key in ('arguments', 'optional_arguments') else expand(value, scope)
    return section

def host_memory_mb():
    return int(subprocess.check_output(['/usr/sbin/sysctl', '-n', 'hw.memsize'], text=True)) // 1048576


class LinuxGuest:
    """Linux ARM64 guests on linux/host (alyx_host): private home, caches and fonts in the run."""
    required = ('host', 'root', 'libs')

    @staticmethod
    def scope(profile, scope):
        return expand_section(profile.get('linux', {}), scope, 'linux', ('root', 'libs'))

    @staticmethod
    def check(section, components, problems):
        root, libs = Path(section['root']), Path(section['libs'])
        if 'steam' in section:
            steam_install.check(section['steam'], section['_title'], root, components['host'], section['system_libs'], problems)
            return
        if not (root / 'clone-manifest.json').is_file():
            problems.append(f'game root is not an isolated clone: {root} (no clone-manifest.json)')
        if not (libs / 'libraries.json').is_file():
            problems.append(f'guest libraries not found: {libs}')

    @staticmethod
    def environment(out, scope):
        return {'VERANTYX_GUEST_HOME': str(out / 'state/guest-home'), 'VERANTYX_OPENVR_ROOT': str(out / 'state/openvr'),
                'KL_MEM_TOTAL_MB': str(scope['memory_mb']), 'XDG_RUNTIME_DIR': scope['monado.ipc_dir'],
                'XDG_CACHE_HOME': str(out / 'cache'), 'XDG_CONFIG_HOME': str(out / 'config'),
                'FONTCONFIG_FILE': str(out / 'config/fonts.conf'), 'FONTCONFIG_PATH': str(out / 'config')}

    @staticmethod
    def command(section, components, arguments):
        return ([str(components['host']), '--run-constrained', '--libdir', section['libs'], '--game', section['root'],
                 '--', *arguments], section['root'])

    @staticmethod
    def prepare(out, plan):
        for name in ('state/guest-home', 'state/openvr', 'cache/fontconfig', 'config'):
            (out / name).mkdir(parents=True, exist_ok=True)
        fonts = ET.Element('fontconfig')  # system fonts, cache inside the run
        ET.SubElement(fonts, 'dir').text = '/System/Library/Fonts'
        ET.SubElement(fonts, 'cachedir').text = str(out / 'cache/fontconfig')
        ET.ElementTree(fonts).write(out / 'config/fonts.conf', encoding='utf-8', xml_declaration=True)
        if plan.get('steam_install'):
            steam_install.prepare(plan['steam_install'], out)


class AndroidGuest:
    """Android/Quest APKs on android/ (quest_host), from a pinned APK and its decoded app tree."""
    required = ('host',)

    @staticmethod
    def scope(profile, scope):
        section = expand_section(profile.get('android', {}), scope, 'android', ('pin', 'app_root', 'apk', 'loader'))
        section['_pin'] = json.loads(Path(section['pin']).read_text())
        return section

    @staticmethod
    def check(section, components, problems):
        pin, app, apk = section['_pin'], Path(section['app_root']), Path(section['apk'])
        if not (app / 'AndroidManifest.xml').is_file():
            problems.append(f'decoded app tree not found: {app}')
        elif ET.parse(app / 'AndroidManifest.xml').getroot().get('package') != pin['package']:
            problems.append(f'{app} is not {pin["package"]}')
        if not apk.is_file():
            problems.append(f'APK not found: {apk}')
        elif section.get('verify_apk', True) and sha256(apk) != pin['sha256']:
            problems.append(f'{apk.name} does not match its pin ({pin["release"]})')
        if 'obb' in section:
            obb = section['obb']
            if not isinstance(obb, dict) or not isinstance(obb.get('path'), str):
                raise ProfileError('android.obb needs a path and its import receipt metadata')
            path = Path(obb['path'])
            expected = f'main.{pin.get("version_code")}.{pin["package"]}.obb'
            if not path.is_absolute() or path.name != expected:
                problems.append(f'Expected an absolute path to {expected}')
            elif not path.is_file():
                problems.append(f'OBB not found: {path}')
            elif path.stat().st_size != obb.get('bytes') or sha256(path) != obb.get('sha256'):
                problems.append(f'{path.name} does not match its import receipt')
        for path in section.get('files', []):
            if not Path(path).exists():
                problems.append(f'missing: {path}')
        saves = section.get('userdata')
        if saves is not None and (not isinstance(saves, str) or not Path(saves).is_absolute()):
            raise ProfileError('android.userdata must be an absolute folder path')

    @staticmethod
    def userdata(section, out):
        """The app's private storage: the profile's own folder, which keeps saves between runs, or
        without one a fresh folder in the run."""
        return Path(section.get('userdata') or Path(out) / 'userdata')

    @staticmethod
    def environment(out, scope):
        return {'DYLD_LIBRARY_PATH': str(Path(scope['vulkan.loader']).parent),
                'KL_GLFB_BACKEND': 'zink',
                'KL_ZINK_DIR': str(scope.get('component.zink', Path(scope['workspace']) / 'build/zink-gles-arm64'))}

    @staticmethod
    def command(section, components, arguments):
        pin = section['_pin']
        mode = (['--native-app', pin['target']] if pin.get('kind') == 'native' else
                ['--openbrush'] if pin.get('target', 'openbrush') == 'openbrush' else ['--unity-app', pin['target']])
        return ([str(components['host']), '--loader', section['loader'], *mode, section['app_root'],
                 '--apk', section['apk'], '--userdata', str(AndroidGuest.userdata(section, section['_run'])), *arguments],
                str(Path(components['host']).parent))

    @staticmethod
    def prepare(out, plan):
        userdata = AndroidGuest.userdata(plan, out)
        userdata.mkdir(parents=True, exist_ok=True)
        if 'obb' in plan:
            source = Path(plan['obb']['path'])
            directory = userdata / 'obb'
            directory.mkdir(exist_ok=True)
            link = directory / source.name
            if link.is_symlink():
                link.unlink()
            link.symlink_to(source)


GUESTS = {'linux': LinuxGuest, 'android': AndroidGuest}


# --- Plan --------------------------------------------------------------------
_AUTO_STACK = object()


def client_vulkan_loader(runtime_json, selected):
    """The Vulkan loader the OpenXR client library links, which sits beside it.

    The game, xrizer and Monado's client share one process, so they must share one loader. A local
    Monado build brings its own copy, and xrizer refuses to run beside a second one. For Android
    guests this folder is also DYLD_LIBRARY_PATH, so it decides which Monado client is loaded."""
    try:
        library = json.loads(Path(runtime_json).read_text())['runtime']['library_path']
        beside = (Path(runtime_json).parent / library).resolve().parent / 'libvulkan.1.dylib'
    except (OSError, ValueError, KeyError, TypeError):
        return selected
    return beside if beside.is_file() else selected


def guest_dependencies(profile, out, base_env, selected_stack, component_set=None,
                       component_overrides=None):
    try:
        selected = (load_stack(environment=base_env, profile=profile['id']) if selected_stack is _AUTO_STACK
                    else effective_stack(selected_stack, profile['id']))
        managed, native = native_selection(selected, profile['guest'])
        raw, sources = resolve_components(profile, selected, managed, component_set=component_set,
                                          overrides=component_overrides)
    except ValueError as error:
        raise ProfileError(str(error)) from error
    scope = {'workspace': workspace(), 'runtime': RUNTIME, 'home': HOME, 'env': base_env,
             'monado.ipc_dir': monado_ipc_dir(base_env),
             'monado.runtime_json': MONADO / 'share/openxr/1/openxr_monado.json',
             'vulkan.loader': Path('/opt/homebrew/lib/libvulkan.1.dylib').resolve()}
    if out is not None:
        scope['run'] = out
    if native:
        scope['monado.runtime_json'] = native['runtime_json']
        if managed.get('vulkan_loader'):
            scope['vulkan.loader'] = managed['vulkan_loader']
        scope['vulkan.loader'] = client_vulkan_loader(native['runtime_json'], scope['vulkan.loader'])
    components, errors, paths = {}, {}, {}
    for name, value in raw.items():
        try:
            path = Path(expand(value, scope)).expanduser().resolve()
            components[name] = path
            paths[name] = {'path': str(path), 'source': sources[name]}
        except ProfileError as error:
            errors[name] = {'path': value, 'exists': False, 'error': str(error)}
            paths[name] = {'path': None, 'source': sources[name], 'error': str(error)}
    runner = RUNTIME / 'bin/threshold-run'
    resolution = {
        'stack': {'id': selected['id'], 'path': selected.get('_path')} if selected else None,
        'runner': {'path': str(runner.resolve()) if runner.is_file() else str(Path(__file__).resolve()),
                   'framework_runner': selected.get('framework_runner') if selected else None},
        'components': paths,
    }
    return selected, native, scope, components, errors, resolution


def build_plan(profile, out, params, component_set, component_overrides, extra_env, extra_args, base_env,
               record_session=True, selected_stack=_AUTO_STACK, steam_root=None):
    guest = GUESTS[profile['guest']]
    steam = None
    if steam_root:
        steam = steam_install.load_game(RUNTIME, profile['id']) if profile['guest'] == 'linux' else None
        if not steam:
            raise ProfileError(f'{profile["id"]} cannot run from a Steam install')
        profile['linux'] = {**profile['linux'], 'root': str(Path(steam_root).expanduser().resolve()),
                            'libs': str(out / 'state/guest-libs')}
    selected, native, scope, components, errors, resolution = guest_dependencies(
        profile, out, base_env, selected_stack, component_set, component_overrides)
    if errors:
        raise ProfileError(next(iter(errors.values()))['error'])
    problems, facts = [], {}
    scope.update({f'component.{k}': v for k, v in components.items()})
    # Parameters: defaults, then --set values.
    values = {}
    specs = dict(profile.get('parameters', {}))
    if profile['guest'] == 'android':
        specs.update(ANDROID_FOVEATION)
    for name, spec in specs.items():
        values[name] = spec.get('default')
    for name, raw_value in params.items():
        if name not in specs:
            raise ProfileError(f'{profile["id"]} has no parameter {name!r}')
        values[name] = parse_parameter(specs[name], raw_value)
    scope.update({f'param.{k}': v for k, v in values.items() if v is not None})
    # Discover the installed client before expanding guest paths or environment.
    profile['_monado_requires'] = service_requirements(profile, scope, native)
    check_installed_monado(profile, problems, facts)
    if not native and facts.get('runtime_json'):
        scope['monado.runtime_json'] = facts['runtime_json']
    try:
        scope['memory_mb'] = host_memory_mb()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        problems.append(f"cannot read this Mac's memory size: {error}")
        scope['memory_mb'] = 0
    section = guest.scope(profile, scope)
    section['_run'] = str(out)
    if steam:
        section.update(steam=steam, _title=profile['title'],
                       system_libs=str(steam_install.system_library_dir(HOME, profile['id'])))
    for name, path in components.items():
        if not path.exists():
            problems.append(f'{name} not found: {path}')
    missing = [k for k in guest.required if k not in components and k not in section]
    if missing:
        raise ProfileError(f'{profile["id"]}: the {profile["guest"]} guest needs {", ".join(missing)}')
    if not problems:
        guest.check(section, components, problems)
    # Selected clients must match the installed service.
    if selected:
        expected = selected['monado_build_tag']
        service_snapshot = selected.get('monado_service_snapshot')
        if service_snapshot and facts.get('service_sha256') not in (service_snapshot['sha256'], service_snapshot['source_sha256']):
            problems.append('installed Monado service differs from the selected package snapshot; activate a matching service')
        runtime_json = Path(native['runtime_json'])
        try:
            library = (runtime_json.parent / json.loads(runtime_json.read_text())['runtime']['library_path']).resolve()
            tag = embedded_tag(library)
        except (OSError, ValueError, KeyError) as error:
            problems.append(f'cannot inspect selected Monado client: {error}')
            tag = None
        if facts.get('service_tag') != expected or tag != expected:
            problems.append(f'selected stack requires Monado {expected}; installed service is {facts.get("service_tag")} and selected client is {tag}; activate a matching service before launching')
        else:
            facts['runtime'] = str(library)
    client_manifest = profile.get('monado', {}).get('client_runtime')
    if client_manifest:
        client_manifest = Path(expand(client_manifest, scope)).expanduser().resolve()
        try:
            library = (client_manifest.parent / json.loads(client_manifest.read_text())['runtime']['library_path']).resolve()
            tag = embedded_tag(library)
            if not tag or tag != facts.get('service_tag'):
                problems.append(f'profile Monado client {tag} does not match installed service {facts.get("service_tag")}')
            else:
                facts['runtime'] = str(library)
        except (OSError, ValueError, KeyError) as error:
            problems.append(f'cannot inspect profile Monado client: {error}')
    service_env = facts.get('service_env', {})
    # Environment: guest basics, Monado client settings, the profile's, then --env.
    env = guest.environment(out, scope)
    env.update({'XR_RUNTIME_JSON': str(scope['monado.runtime_json'])})
    env.update({k: service_env[k] for k in profile.get('monado', {}).get('mirror', []) if k in service_env})
    env.update({k: str(v) for k, v in expand(profile.get('environment', {}), scope).items()})
    if client_manifest:
        env['XR_RUNTIME_JSON'] = str(client_manifest)
    elif native:
        env['XR_RUNTIME_JSON'] = native['runtime_json']
    record = profile.get('record_session', False) and record_session
    if record:
        env['XRT_SESSION_RECORD_DIR'] = str(out / 'session')
        if ' ' in str(out):
            problems.append('the session recording path must not contain spaces')
    if profile['guest'] == 'android':
        android_foveation_environment(values, env)
    env.update(extra_env)
    # Arguments: the profile's, optional ones whose parameter is set, then extra arguments.
    arguments = expand(section.get('arguments', []), scope)
    for item in section.get('optional_arguments', []):
        if values.get(item['parameter']) is not None:
            arguments += expand(item['arguments'], scope)
    arguments += list(extra_args)
    command, cwd = guest.command(section, components, arguments)
    # Processes.
    for item in profile.get('requires_processes', []):
        if not running(item['name']):
            problems.append(item.get('problem', f'{item["name"]} is not running'))
    exclusive = profile.get('exclusive_process', Path(components['host']).name)
    if exclusive and running(exclusive):
        problems.append(f'{profile["title"]} is already running ({exclusive}); quit it first')
    if out.exists():
        problems.append(f'output already exists: {out}')
    if not out.parent.is_dir():
        problems.append(f'output folder does not exist: {out.parent}')
    return {
        'launcher': {'path': str(Path(__file__).resolve()), 'sha256': sha256(Path(__file__))},
        'profile': profile['id'], 'profile_path': profile['_path'], 'title': profile['title'], 'guest': profile['guest'],
        'output': str(out), 'components': {k: str(v) for k, v in components.items()}, 'component_set': component_set,
        'launch_stack': ({k: v for k, v in selected.items() if k not in ('native', 'steam_play')} if selected else None),
        'dependency_resolution': resolution,
        'parameters': values, 'monado_service': {
            **{k: facts.get(k) for k in ('service_tag', 'runtime', 'service_executable', 'service_sha256')},
            'configured_environment': facts.get('service_env', {})},
        'environment': env, 'command': command, 'cwd': cwd, 'record_session': bool(record),
        'restore_files': [str(p) for p in expand(profile.get('restore_files', []), scope)],
        'run_files': {str(Path(section['root']) / k): str(Path(steam['_dir']) / v)
                      for k, v in (steam['run_files'] if steam else {}).items()},
        'steam_install': {k: section[k] for k in ('root', 'system_libs', 'steam')} if steam else None,
        'directories': [str(p) for p in expand(profile.get('directories', []), scope)],
        'after_run': expand(profile.get('after_run'), scope) if profile.get('after_run') else None,
        'file_limit': profile.get('file_limit'), 'problems': problems,
        **({'obb': section['obb']} if profile['guest'] == 'android' and 'obb' in section else {}),
        **({'userdata': section['userdata']} if profile['guest'] == 'android' and 'userdata' in section else {}),
    }


def inherited_environment(base_env):
    return {k: v for k, v in base_env.items() if not k.startswith(CLEAN_PREFIXES) and k not in CLEAN_NAMES}


def sha256(path):
    digest = hashlib.sha256()
    with Path(path).open('rb') as file:
        for block in iter(lambda: file.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def raise_file_limit(minimum):
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    if soft != resource.RLIM_INFINITY and soft < minimum:
        target = minimum if hard == resource.RLIM_INFINITY else min(minimum, hard)
        resource.setrlimit(resource.RLIMIT_NOFILE, (target, hard))
    return resource.getrlimit(resource.RLIMIT_NOFILE)[0]


# --- Run ---------------------------------------------------------------------
class Status:
    """JSON-lines status for launchers such as Threshold XR."""
    def __init__(self, path):
        self.file = Path(path).open('a', buffering=1) if path else None

    def emit(self, event, **fields):
        if self.file:
            self.file.write(json.dumps({'event': event, 'time': time.time(), **fields}) + '\n')


def run(plan, guest_name, timeout, status, quiet=False):
    say = (lambda *a: None) if quiet else (lambda *a: print(*a, flush=True))
    out = Path(plan['output'])
    out.mkdir()
    GUESTS[guest_name].prepare(out, plan)
    for path in plan['directories']:
        Path(path).mkdir(parents=True, exist_ok=True)
    if plan['record_session']:
        (out / 'session').mkdir()
    plan['components_sha256'] = {}
    for name, path in plan['components'].items():
        p = Path(path)
        if p.suffix == '.json' and p.is_file():  # an ICD: hash its library
            try:
                lib = Path(json.loads(p.read_text())['ICD']['library_path'])
                p = lib if lib.is_absolute() else p.parent / lib
            except (KeyError, json.JSONDecodeError):
                pass
        if p.is_file():
            plan['components_sha256'][name] = sha256(p)
    if plan['monado_service'].get('runtime'):
        plan['monado_service']['runtime_sha256'] = sha256(plan['monado_service']['runtime'])
    if plan['file_limit']:
        plan['file_limit_set'] = raise_file_limit(plan['file_limit'])
    saved = {}
    for path in plan['restore_files']:
        p = Path(path)
        if p.is_file():
            saved[path] = p.read_bytes()
            (out / 'restore').mkdir(exist_ok=True)
            (out / 'restore' / p.name).write_bytes(saved[path])
    for path, source in plan['run_files'].items():  # ours for this run; the player's own comes back after it
        p = Path(path)
        saved[path] = p.read_bytes() if p.is_file() else None
        if saved[path] is not None:
            (out / 'restore').mkdir(exist_ok=True)
            (out / 'restore' / p.name).write_bytes(saved[path])
        p.write_bytes(Path(source).read_bytes())
    service_log = MONADO_LOGS / 'monado-service.err.log'
    log_offset = service_log.stat().st_size if service_log.is_file() else None
    started = time.time()
    plan['started'] = datetime.fromtimestamp(started, timezone.utc).isoformat()
    (out / 'run.json').write_text(json.dumps(plan, indent=2) + '\n')

    say(f"{plan['title']} on Monado {plan['monado_service'].get('service_tag')}: run folder {out}")
    if plan['record_session']:
        def marks():
            for _ in sys.stdin:
                (out / 'session/mark-request').touch()
                say('mark requested')
        threading.Thread(target=marks, daemon=True).start()
        say('Recording head and controllers. Press Enter here, or hold both sticks 0.8 s, to mark a moment.')

    stop = {'reason': None, 'at': None}
    with (out / 'game.log').open('wb') as log:
        child = subprocess.Popen(plan['command'], cwd=plan['cwd'],
                                 env={**inherited_environment(os.environ), **plan['environment']},
                                 stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        status.emit('started', pid=child.pid, run=str(out), log=str(out / 'game.log'), profile=plan['profile'])

        def request_stop(reason):
            if stop['reason'] is None and child.poll() is None:
                stop.update(reason=reason, at=time.monotonic())
                say(f'Stopping {plan["title"]} ({reason})')
                status.emit('stopping', reason=reason)
                try:
                    os.killpg(child.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass

        for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(sig, lambda signum, frame: request_stop(signal.Signals(signum).name))
        deadline = time.monotonic() + timeout if timeout else None
        while True:
            try:
                code = child.wait(timeout=1)
                break
            except subprocess.TimeoutExpired:
                pass
            if deadline and time.monotonic() >= deadline:
                request_stop('timeout')
            if stop['at'] is not None and time.monotonic() - stop['at'] > 5:
                try:
                    os.killpg(child.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
    ended = time.time()
    died_by = -code if code < 0 else None
    exit_code = 128 + died_by if died_by else code
    if stop['reason'] == 'timeout':
        exit_code = 124
    elif stop['reason'] is not None:
        exit_code = 130
    text = (out / 'game.log').read_text(errors='replace')[-200000:]
    fault = next((m for m in FAULT_MARKERS if m in text), None)
    crashed = stop['reason'] is None and (died_by in CRASH_SIGNALS or fault is not None)

    process = Path(plan['command'][0]).name
    host_gone = not running(process)
    restored = True
    if host_gone:
        for path, data in saved.items():
            if data is None:
                Path(path).unlink(missing_ok=True)
                continue
            Path(path).write_bytes(data)
            restored &= Path(path).read_bytes() == data
    plan.update(ended=datetime.fromtimestamp(ended, timezone.utc).isoformat(), exit_code=exit_code, signal=died_by,
                stopped_by=stop['reason'], crashed=crashed, fault_marker=fault,
                files_restored=host_gone and restored,
                service_traces=link_service_traces(out, started, ended),
                service_log_copied=copy_service_log(out, log_offset))
    (out / 'run.json').write_text(json.dumps(plan, indent=2) + '\n')
    status.emit('exited', exit_code=exit_code, signal=died_by, stopped_by=stop['reason'], crashed=crashed,
                run=str(out))
    if not host_gone and saved:
        say(f'{process} is still running: restore files are kept in {out / "restore"}')
    say(f'{plan["title"]} exited with {exit_code}{" (crashed)" if crashed else ""}; run folder {out}')
    if plan['after_run']:
        try:
            subprocess.run(plan['after_run'], check=False)
        except OSError as error:
            say(f'(after-run command failed: {error})')
    return exit_code


def describe_profile(profile, selected_stack=_AUTO_STACK):
    _, _, _, components, errors, resolution = guest_dependencies(profile, None, dict(os.environ), selected_stack)
    return {'id': profile['id'], 'title': profile['title'], 'subtitle': profile.get('subtitle'),
            'guest': profile['guest'], 'openxr_application_name': profile.get('openxr_application_name'),
            'system_image': profile.get('system_image'), 'path': profile['_path'],
            'component_sets': sorted(profile.get('component_sets', {})),
            'components': {**{name: {'path': str(path), 'exists': path.exists()}
                              for name, path in components.items()}, **errors},
            'dependency_resolution': resolution}


def check_profiles(selection):
    """Plan every default launch without starting hosts or creating run folders."""
    results = []
    stamp = datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')
    for path in sorted(profiles_dir().glob('*.json')):
        entry = {'id': path.stem}
        try:
            profile = load_profile(str(path))
            entry['id'] = profile['id']
            out = (workspace() / 'runs' / f'{profile["id"]}-{stamp}').resolve()
            plan = build_plan(profile, out, {}, None, {}, {}, [], dict(os.environ), selected_stack=selection)
            entry.update(dependency_resolution=plan['dependency_resolution'], problems=plan['problems'])
        except (ProfileError, ValueError, OSError, KeyError) as error:
            entry['problems'] = [str(error)]
        results.append(entry)
    if not results:
        raise ProfileError(f'no profiles in {profiles_dir()}')
    return results


class SteamProblems(Exception):
    """Something about a Steam game that the player can act on."""

    def __init__(self, problems):
        super().__init__('; '.join(problems))
        self.problems = problems


def steam_app(appid, arguments):
    """The game with this Steam app ID, and the player's own arguments for it."""
    linux = steam_install.app_profile(RUNTIME, appid)
    if linux:
        defaults = steam_install.load_game(RUNTIME, linux).get('steam_arguments', [])
        return linux, steam_install.player_arguments(arguments, defaults)
    android = next((g['id'] for g in android_steam.games(RUNTIME) if str(g['appid']) == str(appid)), None)
    if android:
        return android, []  # Android games take no arguments
    raise SteamProblems(["Threshold XR cannot run this game this way. In Steam, open the game's Properties, then "
                         'Compatibility, and choose a different tool'])


def android_steam_profile(game, root, status, dry_run):
    problems = android_steam.problems(game, root)
    if problems:
        raise SteamProblems(problems)
    try:
        if dry_run and not android_steam.prepared(android_steam.support(HOME) / 'SteamGames' / game['id'],
                                                  Path(root).resolve() / game['apk']):
            raise ValueError(f'{game["title"]} has not been set up yet; the first start does that')
        folder, record = android_steam.prepare(RUNTIME, HOME, game, root,
                                               lambda: status.emit('preparing', title=game['title']))
        return android_steam.profile(RUNTIME, HOME, game, root, folder, record)
    except (OSError, ValueError, KeyError, zipfile.BadZipFile, ET.ParseError, subprocess.CalledProcessError) as error:
        raise SteamProblems([str(error)]) from error


def back_up(saves, step, status):
    """Look after the save around a run. A problem here is reported, and never stops the game."""
    try:
        note = getattr(saves, step)() if saves else None
        if note:
            print(f'Saves: {note}', flush=True)
    except save_backup.ERRORS as error:
        print(f'threshold-run: the save was not backed up: {error}', file=sys.stderr)
        status.emit('save_problem', message=str(error))


def main(argv=None):
    # Pruning cannot remove packages while any launcher is using this store.
    with ExitStack() as cleanup:
        return main_with_cleanup(argv, cleanup)


def main_with_cleanup(argv, cleanup):
    parser = argparse.ArgumentParser(prog='threshold-run', description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('profile', nargs='?', help='profile id (profiles/<id>.json) or a .json path')
    parser.add_argument('--stack', type=Path, help='Threshold XR launch-stack JSON (also THRESHOLD_LAUNCH_STACK)')
    parser.add_argument('--list', action='store_true', help='list profiles')
    parser.add_argument('--check-all', action='store_true', help='check every default profile without launching')
    parser.add_argument('--json', action='store_true', help='JSON output for listing, checks or dry runs')
    parser.add_argument('--output', type=Path, help='new run folder (default <workspace>/runs/<id>-<UTC time>)')
    parser.add_argument('--timeout', type=int, default=0, help='seconds before the app is stopped; 0 for no limit')
    parser.add_argument('--set', action='append', default=[], metavar='NAME=VALUE',
                        help='set a profile parameter (Android also supports foveation, centre, strength, falloff and sigma)')
    parser.add_argument('--components', metavar='SET', help="use one of the profile's alternative component sets")
    parser.add_argument('--component', action='append', default=[], metavar='NAME=PATH', help='override one component')
    parser.add_argument('--steam-install', type=Path, metavar='DIR',
                        help="run the game from this Steam install folder instead of the profile's prepared copy")
    parser.add_argument('--steam-app', metavar='ID', help='with --steam-install, choose the game by its Steam app ID; arguments '
                        "after -- are the ones Steam gave, and only the player's own are passed on")
    parser.add_argument('--env', action='append', default=[], metavar='KEY=VALUE', help='extra app environment')
    parser.add_argument('--no-record', action='store_true', help='do not record head and controller poses')
    parser.add_argument('--status-file', type=Path, help='append JSON-lines status events here')
    parser.add_argument('--dry-run', action='store_true', help='print the checks and launch plan, start nothing')
    # Application arguments are only what follows a literal --, split off before parsing, so an
    # option can never be taken as an application argument (argparse's REMAINDER would).
    argv = list(sys.argv[1:] if argv is None else argv)
    extra = argv[argv.index('--') + 1:] if '--' in argv else []
    argv = argv[:argv.index('--')] if '--' in argv else argv
    a = parser.parse_args(argv)
    try:
        if a.stack:
            os.environ['THRESHOLD_LAUNCH_STACK'] = str(a.stack.expanduser().resolve())
        selection = load_stack()
        if selection and selection.get('package_store'):
            cleanup.enter_context(store_lock(selection['package_store'], usage=True))
        if a.check_all:
            if (a.list or a.profile or a.set or a.components or a.component or a.env or extra or a.output or a.steam_install or a.steam_app
                    or a.status_file or a.timeout or a.no_record or a.dry_run):
                parser.error('--check-all accepts only --stack and --json')
            entries = check_profiles(selection)
            if a.json:
                print(json.dumps(entries, indent=2))
            else:
                for entry in entries:
                    detail = '; '.join(entry['problems']) or 'checks passed'
                    print(f"{entry['id']}: {detail}")
            return 1 if any(entry['problems'] for entry in entries) else 0
        if a.list:
            entries = [describe_profile(p, selection) for p in list_profiles()]
            if a.json:
                print(json.dumps(entries, indent=2))
            else:
                for e in entries:
                    ok = all(c['exists'] for c in e['components'].values())
                    print(f"  {e['id']:14s} {e['guest']:8s} {e['title']}{'' if ok else '  (components missing)'}")
            return 0
        if a.steam_app and (a.profile or not a.steam_install):
            parser.error('--steam-app needs --steam-install and no profile')
        if not a.profile and not a.steam_app:
            parser.error('give a profile (see --list)')
        if a.timeout < 0:
            parser.error('--timeout must be 0 (no limit) or positive')
        status = Status(a.status_file)
        if status.file:
            cleanup.callback(status.file.close)
        if a.steam_app:
            a.profile, extra = steam_app(a.steam_app, extra)
        android_game = android_steam.load_game(RUNTIME, a.profile) if a.steam_install else None
        profile = (android_steam_profile(android_game, a.steam_install, status, a.dry_run) if android_game
                   else load_profile(a.profile, steam=bool(a.steam_install)))

        def pairs(items, flag):
            result = {}
            for item in items:
                key, sep, value = item.partition('=')
                if not sep or not key:
                    parser.error(f'{flag} needs NAME=VALUE, not {item!r}')
                result[key] = value
            return result
        env_extra = pairs(a.env, '--env')
        for key in env_extra:
            if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', key):
                parser.error(f'--env: {key!r} is not an environment variable name')
        stamp = datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')
        out = (a.output or workspace() / 'runs' / f'{profile["id"]}-{stamp}').expanduser().resolve()
        plan = build_plan(profile, out, pairs(a.set, '--set'), a.components, pairs(a.component, '--component'),
                          env_extra, extra, dict(os.environ), record_session=not a.no_record,
                          selected_stack=selection, steam_root=None if android_game else a.steam_install)
    except SteamProblems as error:
        for problem in error.problems:
            print(f'threshold-run: {problem}', file=sys.stderr)
        status.emit('problems', problems=error.problems)
        return 2
    except (ProfileError, ValueError) as error:
        print(f'threshold-run: {error}', file=sys.stderr)
        return 2
    if a.dry_run:
        print(json.dumps(plan, indent=2))
        print('\n'.join(['Problems:'] + ['  ' + p for p in plan['problems']]) if plan['problems'] else 'Checks passed.',
              file=sys.stderr)
        return 0
    if plan['problems']:
        for problem in plan['problems']:
            print(f'threshold-run: {problem}', file=sys.stderr)
        status.emit('problems', problems=plan['problems'])
        return 2
    saves = save_backup.Saves(HOME, android_game) if android_game and 'saves' in android_game else None
    back_up(saves, 'before_start', status)
    code = run(plan, profile['guest'], a.timeout, status)
    if not running(Path(plan['command'][0]).name):
        back_up(saves, 'after_exit', status)
    return code


if __name__ == '__main__':
    sys.exit(main())
