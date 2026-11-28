#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Create a local quest-host pin from a Unity OpenXR APK, optionally staging it.

Requires apktool. Does not launch an app or access a headset.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile

ANDROID_DIR = Path(__file__).resolve().parents[1]
# App trees live in the workspace (THRESHOLD_WORKSPACE).
ROOT = Path(os.environ.get('THRESHOLD_WORKSPACE', Path.home() / 'Code/alyx-native')).expanduser().resolve()
ANDROID = '{http://schemas.android.com/apk/res/android}'
BOOT = 'assets/bin/Data/boot.config'
REQUIRED = ('libmain.so', 'libunity.so', 'libUnityOpenXR.so')


def sha256(path):
    with Path(path).open('rb') as stream:
        return stream_sha256(stream)


def stream_sha256(stream):
    digest = hashlib.sha256()
    for chunk in iter(lambda: stream.read(1 << 20), b''):
        digest.update(chunk)
    return digest.hexdigest()


def scalar(value):
    """Read only the simple scalar forms apktool emits for version metadata."""
    value = value.strip()
    if value.startswith('"'):
        return str(json.loads(value))
    if value.startswith("'") and value.endswith("'"):
        return value[1:-1].replace("''", "'")
    if value and not any(c in value for c in '#{}[]\n'):
        return value
    raise ValueError('Unsupported apktool version metadata; supply --release if needed.')


def version_info(tree):
    # Avoid a YAML dependency: inspect only apktool's versionInfo scalar block.
    match = re.search(r'^versionInfo:\s*\n((?:[ \t]+[^\n]*\n?)+)',
                      (tree / 'apktool.yml').read_text(), re.M)
    if not match:
        raise ValueError('apktool.yml has no versionInfo block.')
    info = {}
    for name in ('versionCode', 'versionName'):
        value = re.search(r'^\s+' + name + r':\s*(.+)$', match[1], re.M)
        if value:
            info[name] = scalar(value[1])
    return info


def inspect_apk(apk):
    with zipfile.ZipFile(apk) as archive:
        for name in archive.namelist():
            path = Path(name)
            if path.is_absolute() or '..' in path.parts or '\\' in name:
                raise ValueError('APK contains an unsafe ZIP path.')
        missing = [name for name in REQUIRED if 'lib/arm64-v8a/' + name not in archive.namelist()]
        if missing:
            raise ValueError('Requires an ARM64 Unity OpenXR APK; missing: ' + ', '.join(missing))
        if BOOT not in archive.namelist():
            raise ValueError('APK has no Unity boot.config.')
        boot = archive.read(BOOT).decode('utf-8')
        config = dict(line.strip().split('=', 1) for line in boot.splitlines() if '=' in line)
        if config.get('xrsdk-pre-init-library') != 'UnityOpenXR':
            raise ValueError('APK does not select UnityOpenXR for XR initialization.')
        return config, 'lib/arm64-v8a/libovrplatformloader.so' in archive.namelist()


def make_pin(apk, tree, config, platform_sdk, app=None, target=None, release=None):
    manifest = ET.parse(tree / 'AndroidManifest.xml').getroot()
    package = manifest.get('package') or ''
    if not re.fullmatch(r'[A-Za-z][\w]*(?:\.[A-Za-z_][\w]*)+', package):
        raise ValueError('Decoded manifest has an invalid package.')
    version = version_info(tree)
    version_code = int(version['versionCode'])
    release = release or version.get('versionName') or str(version_code)
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._+-]{0,79}', release):
        raise ValueError('Release must be a safe filename component; supply --release.')
    target = target or re.sub(r'[^a-z0-9]+', '-', package.lower()).strip('-')
    if not re.fullmatch(r'[a-z][a-z0-9-]{0,79}', target):
        raise ValueError('Target must start with a letter and contain at most 80 lowercase letters, digits or hyphens.')
    if target == 'openbrush':
        raise ValueError('Target openbrush is reserved for the existing app-specific tracking override.')
    application = manifest.find('application')
    label = application.get(ANDROID + 'label', '') if application is not None else ''
    if label.startswith('@string/'):
        strings = tree / 'res/values/strings.xml'
        label = next((n.text for n in ET.parse(strings).getroot().findall('string')
                      if n.get('name') == label[8:]), '') if strings.is_file() else ''
    if label.startswith('@'):
        label = ''
    return {'app': app or label or package, 'target': target, 'kind': 'unity',
            'release': release, 'asset': apk.name, 'bytes': apk.stat().st_size,
            'sha256': sha256(apk), 'package': package, 'version_code': version_code,
            'provenance': 'Local APK; hash computed locally, not an upstream release attestation.',
            'xr_pre_init_library': config['xrsdk-pre-init-library'],
            'unity_boot_config': config, 'meta_platform_sdk_present': platform_sdk,
            'configured_renderer': 'unverified', 'headset_validated': False}


def create(apk, output, app_root=None, app=None, target=None, release=None, *, extract_assets=True, extract_libraries=True):
    apk, output = Path(apk).expanduser().resolve(), Path(output).expanduser().resolve()
    app_root = Path(app_root).expanduser().resolve() if app_root else None
    if app_root and (output == app_root or app_root in output.parents):
        raise ValueError('Pin output must be outside the decoded app-root.')
    if output.exists() or (app_root and app_root.exists()):
        raise ValueError('Pin and app-root outputs must be new paths; existing files are not replaced.')
    config, platform_sdk = inspect_apk(apk)
    # Decode inside the destination filesystem so staging uses an atomic rename.
    parent = app_root.parent if app_root else output.parent
    parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.quest-pin-', dir=parent) as temp:
        work = Path(temp)
        tree = work / 'decoded'
        # apktool only needs the manifest and resources to decode Android metadata.
        # Avoid materializing DEX, foreign ABIs and the entire asset tree twice.
        metadata_apk = work / 'metadata.apk'
        with zipfile.ZipFile(apk) as archive, zipfile.ZipFile(metadata_apk, 'w', compression=zipfile.ZIP_DEFLATED) as metadata:
            for entry in archive.infolist():
                if entry.filename in ('AndroidManifest.xml', 'resources.arsc') or entry.filename.startswith('res/'):
                    with archive.open(entry) as incoming, metadata.open(entry.filename, 'w') as outgoing:
                        shutil.copyfileobj(incoming, outgoing, length=1 << 20)
        subprocess.run(['apktool', 'd', '-s', '-p', str(work / 'framework'),
                        '-o', str(tree), str(metadata_apk)], check=True, stdout=sys.stderr)
        if app_root:
            with zipfile.ZipFile(apk) as archive:
                for entry in archive.infolist():
                    if (extract_libraries and entry.filename.startswith('lib/arm64-v8a/')) or entry.filename == BOOT or (extract_assets and entry.filename.startswith('assets/')):
                        archive.extract(entry, tree)
            if not extract_libraries:
                (tree / 'lib/arm64-v8a').mkdir(parents=True, exist_ok=True)
        else:
            # The boot config is the only payload required when creating just a pin.
            with zipfile.ZipFile(apk) as archive:
                archive.extract(BOOT, tree)
        pin = make_pin(apk, tree, config, platform_sdk, app, target, release)
        with zipfile.ZipFile(apk) as archive:
            libraries = {}
            for name in sorted(archive.namelist()):
                if name.startswith('lib/arm64-v8a/') and name.endswith('.so'):
                    with archive.open(name) as stream:
                        libraries[Path(name).name] = stream_sha256(stream)
        record = {'apk': str(apk), 'pin': str(output), 'sha256': pin['sha256'], 'package': pin['package'],
                  'libraries': libraries,
                  'metadata': {name: sha256(tree / name) for name in ('AndroidManifest.xml', 'apktool.yml', BOOT)}}
        (tree / 'quest-preparation.json').write_text(json.dumps(record, indent=2) + '\n')
        output.parent.mkdir(parents=True, exist_ok=True)
        # Exclusive creation also protects against another process publishing this pin.
        with output.open('x') as stream:
            json.dump(pin, stream, indent=2)
            stream.write('\n')
        if app_root:
            try:
                if app_root.exists():
                    raise ValueError('App-root appeared during decoding; refusing to replace it.')
                os.rename(tree, app_root)
            except BaseException:
                output.unlink()
                raise
    result = {'pin': str(output), 'app_root': str(app_root) if app_root else None,
              'headset_validated': False, 'configured_renderer': 'unverified'}
    if app_root:
        result['dry_run_command'] = shlex.join([sys.executable, str(ANDROID_DIR / 'run-headset.py'),
            '--pin', str(output), '--apk', str(apk), '--app-root', str(app_root), '--dry-run'])
    else:
        result['prepare_command'] = shlex.join([sys.executable, str(ANDROID_DIR / 'prepare-openbrush.py'),
            '--pin', str(output), '--apk', str(apk), '--output', str(ROOT / 'workspace/quest-apps' / f"{pin['target']}-{pin['release']}")])
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--apk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True, help='New pin JSON path (normally workspace/quest-pins/)')
    parser.add_argument('--app-root', type=Path, help='Also keep the decoded app tree at this new path')
    parser.add_argument('--app', help='Override the display name')
    parser.add_argument('--target', help='Override the stable target name (default derived from package)')
    parser.add_argument('--release', help='Override the version name for the pin')
    args = parser.parse_args(argv)
    if not shutil.which('apktool'):
        parser.error('apktool is required (on macOS: brew install apktool).')
    try:
        result = create(args.apk, args.output, args.app_root, args.app, args.target, args.release)
    except (OSError, ValueError, KeyError, ET.ParseError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        parser.exit(1, f'error: {error}\n')
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
