#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Inspect and prepare Quest APKs through engine adapters. Never starts a guest.

--inspect emits threshold-runtime/apk-inspection-1. Preparation emits
threshold-runtime/apk-preparation-1 and writes a launch profile in a new output folder.
The caller publishes that profile into its catalog only after successful preparation.
Pins identify APK bytes; preparation receipts record the adapter and inputs; profiles
select launch components and settings. These are separate from headset validation.
"""
import argparse
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import struct
import xml.etree.ElementTree as ET
import sys
import zipfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import apk_inspection
import quest_pin
from quest_storage import copy_managed

RUNTIME = Path(__file__).resolve().parents[2]
SOURCE_PIN = RUNTIME / 'android/sourcevr-0.1.28.json'
GAME_TITLES = {'hl2': 'Half-Life 2', 'lostcoast': 'Half-Life 2: Lost Coast',
               'ep1': 'Half-Life 2: Episode One', 'ep2': 'Half-Life 2: Episode Two', 'portal': 'Portal'}


def source_preparer():
    spec = importlib.util.spec_from_file_location('sourcevr_preparer', RUNTIME / 'android/prepare-sourcevr.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# Klepton's default GLES path: Mesa Zink over KosmicKrisp.
ZINK_DEFAULT = '${workspace}/build/zink-gles-arm64'
ZINK_FILES = ('${component.zink}/src/egl/libEGL.dylib', '${component.zink}/src/mesa/glapi/es2api/libGLESv2.dylib')
ZINK_ENVIRONMENT = {'KL_GLFB': '1', 'KL_GLFB_BACKEND': 'zink',
                    'KL_ZINK_DIR': '${component.zink}', 'KL_GLFB_SIZE': '64x64'}


class UnityOpenXR:
    id, engine = 'unity-openxr', 'Unity'

    @staticmethod
    def matches(info, names):
        return info['boot_config'].get('xrsdk-pre-init-library') == 'UnityOpenXR'

    @staticmethod
    def problems(info, names, digest):
        missing = [name for name in quest_pin.REQUIRED if 'lib/arm64-v8a/' + name not in names]
        return ['Requires ARM64 libraries: ' + ', '.join(missing)] if missing else []

    @staticmethod
    def requirements(info):
        return []

    @staticmethod
    def prepare(apk, pin, tree, game, content, portal_content, *, apk_assets=False, apk_libraries=False):
        quest_pin.create(apk, pin, tree, extract_assets=not apk_assets, extract_libraries=not apk_libraries)
        # Unity picks GLES or Vulkan at runtime, so the APK can't say which it needs. Back EGL with Zink in every case;
        # it only takes effect when the guest uses EGL, and without it GLES titles fail xrGetOpenGLESGraphicsRequirementsKHR.
        return {'component_defaults': {'zink': ZINK_DEFAULT},
                'files': ([] if apk_libraries else ['${android.app_root}/lib/arm64-v8a/libmain.so']) + list(ZINK_FILES), 'environment': dict(ZINK_ENVIRONMENT)}


class SourceVR:
    id, engine = 'sourcevr', 'SourceVR (native)'

    @staticmethod
    def matches(info, names):
        return info['package'] == 'com.sourcevrport.hl2vr' or any(name.startswith('assets/sourcevr/v1/native/') and name.endswith('.load') for name in names)

    @staticmethod
    def problems(info, names, digest):
        expected = json.loads(SOURCE_PIN.read_text())
        if digest != expected['sha256']:
            return [f"SourceVR preparation supports the pinned {expected['release']} APK only; this APK has a different SHA-256."]
        return []

    @staticmethod
    def requirements(info):
        module = source_preparer()
        if 'arm64-v8a' not in info['abis']:
            info['abis'].append('arm64-v8a')  # The pinned native graph stores its libraries under assets.
        if 'OpenXR' not in info['xr_apis']:
            info['xr_apis'].append('OpenXR')
        return [{'id': game, 'title': GAME_TITLES[game], 'content_folders': module.CONTENT[game]} for game in GAME_TITLES]

    @staticmethod
    def prepare(apk, pin, tree, game, content, portal_content, *, apk_assets=False, apk_libraries=False):
        module = source_preparer()
        if game not in module.CONTENT:
            raise ValueError('Choose a SourceVR game before preparing.')
        missing = []
        for name in module.CONTENT[game]:
            parent = portal_content if name == 'portal' else content
            if not parent or not (Path(parent).expanduser() / name).is_dir():
                missing.append(name)
        if missing:
            raise ValueError('Select retail game folders containing: ' + ', '.join(missing))
        shutil.copyfile(SOURCE_PIN, pin)  # Preserve the known release identity, rather than creating a new attestation.
        command = [sys.executable, str(RUNTIME / 'android/prepare-sourcevr.py'), '--apk', str(apk),
                   '--output', str(tree), '--pin', str(pin), '--game', game,
                   '--framework', str(tree.parent / 'apktool-framework')]
        if content:
            command += ['--content', str(Path(content).expanduser().resolve())]
        if portal_content:
            command += ['--portal-content', str(Path(portal_content).expanduser().resolve())]
        if apk_assets:
            command.append('--apk-assets')
        if apk_libraries:
            command.append('--apk-libraries')
        subprocess.run(command, check=True, stdout=sys.stderr)
        stage = json.loads((tree / 'sourcevr-stage.json').read_text())
        if stage['content_missing'] or not stage['private_gameinfo']:
            raise ValueError('SourceVR content is incomplete: gameinfo.txt and all required retail folders must be present.')
        return {'title': f'{GAME_TITLES[game]} (SourceVR)',
                'component_defaults': {'zink': ZINK_DEFAULT},
                'files': ([] if apk_libraries else ['${android.app_root}/lib/arm64-v8a/liblauncher.so']) + ['${android.app_root}/quest-env', *ZINK_FILES],
                'environment': dict(ZINK_ENVIRONMENT)}


# Ordered by specificity: app exceptions take precedence over engine defaults.
ADAPTERS = (SourceVR, UnityOpenXR)
OBB_GUID = 'assets/unity_obb_guid'


def read_obb_guid(archive, entry):
    if archive.getinfo(entry).file_size > 128:
        raise ValueError('Invalid Unity expansion GUID.')
    guid = archive.read(entry).strip()
    if not guid:
        raise ValueError('Empty Unity expansion GUID.')
    return guid


def check_obb(apk, obb):
    with zipfile.ZipFile(apk) as apk_archive, zipfile.ZipFile(obb) as obb_archive:
        apk_guid = read_obb_guid(apk_archive, OBB_GUID)
        for entry in ('unity_obb_guid', OBB_GUID):
            if entry in obb_archive.namelist():
                if read_obb_guid(obb_archive, entry) != apk_guid:
                    raise ValueError('The OBB Unity GUID does not match the APK.')
                return
    raise ValueError('The OBB does not contain a Unity expansion GUID.')


def inspect(apk, obb=None, *, companion_dir=None):
    apk = Path(apk).expanduser().absolute()
    with zipfile.ZipFile(apk) as archive:
        info, names = apk_inspection.metadata(archive)
    digest = quest_pin.sha256(apk)
    adapter = next((candidate for candidate in ADAPTERS if candidate.matches(info, names)), None)
    if adapter:
        engine = adapter.engine
        problems = adapter.problems(info, names, digest)
    else:
        engine = ('Unreal' if any(name.endswith(('/libUE4.so', '/libUnreal.so')) for name in names) else
                  'Unity' if any(name.endswith('/libunity.so') for name in names) else
                  'Android NativeActivity' if any(name.endswith('NativeActivity') for name in info['activities']) else 'Unknown')
        problems = [f'No preparation adapter is available for {engine}. This APK needs runtime support before import. Use Add Application for an externally prepared launcher.']
    warnings = ['Preparation does not establish headset compatibility.']
    expansion = None
    if adapter is UnityOpenXR and OBB_GUID in names:
        package, version = info['package'], info['version_code']
        if not re.fullmatch(r'[A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)+', package) or not re.fullmatch(r'[0-9]+', version):
            problems.append('The APK needs a valid package and version code to identify its OBB.')
        else:
            name = f'main.{int(version)}.{package}.obb'
            source = Path(obb).expanduser() if obb else (companion_dir or apk.parent) / name
            expansion = {'name': name}
            if not source.is_file():
                problems.append(f'Matching OBB required: {name}. Place it beside the APK or pass --obb.')
            elif source.name != name:
                problems.append(f'Expected the matching OBB filename {name}.')
            else:
                try:
                    check_obb(apk, source)
                    expansion.update(path=str(source.resolve()), bytes=source.stat().st_size)
                except (OSError, ValueError, zipfile.BadZipFile) as error:
                    problems.append(f'Invalid Unity OBB: {error}')
    elif obb:
        problems.append('This APK does not declare a supported Unity expansion.')
    requirements = adapter.requirements(info) if adapter and not problems else []
    if info['meta_platform_sdk_present']:
        warnings.append('Meta Platform SDK detected; entitlement or platform services may require additional runtime support.')
    return dict(schema='threshold-runtime/apk-inspection-1', **info, sha256=digest, bytes=apk.stat().st_size,
                engine=engine, adapter=adapter.id if adapter else None, supported=adapter is not None and not problems,
                problems=problems, warnings=warnings, games=requirements, obb=expansion,
                dependencies=[{'name': 'apktool', 'available': bool(shutil.which('apktool'))}])


def profile_for(info, apk, pin, tree, identifier, options, components):
    shared = {'host', 'kk_icd', 'openxr_loader', 'monado_client_manifest',
              *options.get('component_defaults', {})} - components.keys()
    environment = {'VK_DRIVER_FILES': '${component.kk_icd}', 'KL_VULKAN_LIBRARY': '${vulkan.loader}',
                   'KL_VK_STRICT': '1', 'KL_VK_ASYNC_PIPELINES': '0', 'QXR_APP_FRAMES': '0', 'QXR_APP_SECONDS': '0',
                   'QXR_APP_INSPECT': '0', 'QXR_REMOTE_INPUT': '0', 'XRT_MACOS_CLIENT_COMPOSITOR': '0',
                   'OXR_VIEWPORT_SCALE_PERCENTAGE': '${param.scale}'}
    environment.update(options['environment'])
    metadata = json.loads(pin.read_text())
    return {'schema': 'threshold-runtime/app-profile-1', 'id': identifier,
            'title': options.get('title') or metadata.get('app') or info['title'],
            'subtitle': f"Imported {info['engine']} APK · compatibility unverified", 'guest': 'android', 'system_image': 'cube',
            'components': dict(components), 'shared_components': sorted(shared),
            'parameters': {'scale': {'type': 'int', 'default': 50, 'min': 20, 'max': 100, 'help': 'Render scale percentage'}},
            'android': {'pin': str(pin), 'app_root': str(tree), 'apk': str(apk), 'loader': '${component.openxr_loader}', 'files': options['files'],
                        **({'obb': options['obb']} if 'obb' in options else {})},
            'environment': environment, 'exclusive_process': 'quest_host',
            'preparation': {'schema': 'threshold-runtime/apk-preparation-1', 'adapter': info['adapter'], 'receipt': str(pin.parent / 'preparation.json')},
            'monado': {'client_runtime': '${component.monado_client_manifest}',
                       'requires': {'PSVR2_SENSE_6DOF': '1', 'PSVR2_CAMERA_STREAMS': '1'}, 'mirror': ['XRT_MACOS_REFRESH_RATE_HZ']}}


def prepare(apk, output, identifier, expected_sha256, game=None, content=None, portal_content=None, components=None, *, obb=None, apk_assets=False, apk_libraries=False):
    apk_assets = apk_assets or apk_libraries
    if not re.fullmatch(r'[a-z][a-z0-9-]{0,79}', identifier):
        raise ValueError('Profile ID must use lowercase letters, digits and hyphens, starting with a letter (at most 80 characters).')
    output = Path(output).expanduser().absolute()
    # Exclusive creation: never remove or modify a pre-existing output folder, including on failure.
    output.mkdir(parents=True, exist_ok=False)
    try:
        copied = output / 'application.apk'
        apk = Path(apk).expanduser().absolute()
        apk_storage = copy_managed(apk, copied)
        info = inspect(copied, obb, companion_dir=apk.parent)
        if info['sha256'] != expected_sha256:
            raise ValueError('The APK changed since inspection. Select it again before importing.')
        if not info['supported']:
            raise ValueError('; '.join(info['problems']))
        if not shutil.which('apktool'):
            raise ValueError('apktool is required. Install it with Homebrew: brew install apktool')
        adapter = next(candidate for candidate in ADAPTERS if candidate.id == info['adapter'])
        pin, tree = output / 'pin.json', output / 'app'
        options = adapter.prepare(copied, pin, tree, game, content, portal_content, apk_assets=apk_assets, apk_libraries=apk_libraries)
        if apk_assets:
            options['environment']['QXR_APK_ASSETS'] = '1'
        if apk_libraries:
            options['environment']['QXR_APK_LIBRARIES'] = '1'
        expansion = info['obb']
        if expansion:
            managed = output / expansion['name']
            obb_storage = copy_managed(expansion['path'], managed)
            check_obb(copied, managed)
            options['obb'] = {'path': str(managed), 'bytes': managed.stat().st_size, 'sha256': quest_pin.sha256(managed)}
        profile = profile_for(info, copied, pin, tree, identifier, options, components or {})
        result = {'schema': 'threshold-runtime/apk-preparation-1', 'adapter': info['adapter'], 'sha256': info['sha256'],
                  'package': info['package'], 'game': game,
                  'content': str(Path(content).expanduser().resolve()) if content else None,
                  'portal_content': str(Path(portal_content).expanduser().resolve()) if portal_content else None,
                  'profile': str(output / 'profile.json'),
                  'pin': str(pin), 'app_root': str(tree), 'headset_validated': False,
                  'warnings': info['warnings'], 'obb': options.get('obb')}
        result['storage'] = {'apk': apk_storage,
                             'assets': 'apk' if apk_assets else 'extracted',
                             'libraries': 'apk' if apk_libraries else 'extracted',
                             **({'obb': obb_storage} if expansion else {})}
        (output / 'inspection.json').write_text(json.dumps(info, indent=2) + '\n')
        (output / 'preparation.json').write_text(json.dumps(result, indent=2) + '\n')
        (output / 'profile.json').write_text(json.dumps(profile, indent=2) + '\n')
        return result
    except BaseException:
        shutil.rmtree(output)
        raise


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--inspect', action='store_true')
    parser.add_argument('--apk', type=Path, required=True)
    parser.add_argument('--obb', type=Path, help='Matching Unity main OBB if it is not beside the APK')
    parser.add_argument('--apk-assets', action='store_true', help='Experimental APK-backed assets; requires an APK_ASSETS=1 host')
    parser.add_argument('--apk-libraries', action='store_true', help='Also decode native libraries from the APK in memory; implies --apk-assets')
    parser.add_argument('--output', type=Path)
    parser.add_argument('--id')
    parser.add_argument('--expected-sha256')
    parser.add_argument('--game', choices=GAME_TITLES)
    parser.add_argument('--content', type=Path)
    parser.add_argument('--portal-content', type=Path)
    parser.add_argument('--components-json', type=Path, help='String-to-path component overrides, normally adopted from existing profiles')
    args = parser.parse_args(argv)
    try:
        if args.inspect:
            result = inspect(args.apk, args.obb)
        else:
            if not args.output or not args.id or not args.expected_sha256:
                parser.error('preparation requires --output, --id and --expected-sha256')
            components = json.loads(args.components_json.read_text()) if args.components_json else {}
            if not isinstance(components, dict) or not all(isinstance(k, str) and isinstance(v, str) for k, v in components.items()):
                raise ValueError('Components must be a JSON object of string paths.')
            result = prepare(args.apk, args.output, args.id, args.expected_sha256, args.game, args.content, args.portal_content, components, obb=args.obb, apk_assets=args.apk_assets, apk_libraries=args.apk_libraries)
        print(json.dumps(result, indent=2))
    except (OSError, ValueError, KeyError, IndexError, struct.error, ET.ParseError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        parser.exit(1, f'error: {error}\n')
    return 0


if __name__ == '__main__':
    main()
