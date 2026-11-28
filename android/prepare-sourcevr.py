#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Stage a pinned SourceVR APK as a quest-host native app tree.

This reproduces what SourceVR's Java launcher does before its NativeActivity
loads the engine, without running the launcher:

* the bootstrap loads each library in sourcevr/v1/native/<game>.load straight
  from the APK; here they are extracted under their real names instead, and
  liblauncher's ANativeActivity_onCreate is entered directly;
* the overlay and VR layer manifests (sha256 -> path rows) are staged from the
  content-addressed blobs under data/sourcevr_runtime_data/v1, as the launcher's
  ProfileAssetStage does;
* SourceVRPort/common holds the user's retail folders (symlinked, never copied
  into the repository), SourceVRPort/user the saves;
* quest-env records the engine environment MainActivity.setupEngineEnvironment
  would set. EXTRAS_VPK_PATH and VR_CONTENT_PATH are comma-separated.

Every blob is checked against its content address. Retail game files are never
written or modified.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import zipfile

HERE = Path(__file__).resolve().parent
# Builds, app trees, APKs and runs live in the workspace (THRESHOLD_WORKSPACE).
ROOT = Path(os.environ.get('THRESHOLD_WORKSPACE', Path.home() / 'Code/alyx-native')).expanduser().resolve()
# ProfileAssetStage.vrLayers, in the launcher's order.
VR_LAYERS = {
    'hl2': ['hl2bodyhla', 'hl2bodyvr', 'hl2vr'],
    'lostcoast': ['hl2bodyhla', 'hl2bodyvr', 'hl2vr'],
    'ep1': ['ep1vr', 'hl2bodyhla', 'hl2bodyvr', 'hl2vr'],
    'ep2': ['ep2vr', 'ep1vr', 'hl2bodyhla', 'hl2bodyvr', 'hl2vr'],
    'portal': ['portalvr'],
}
# Retail folders each campaign needs (README "Import your game content").
CONTENT = {
    'hl2': ['hl2', 'platform'],
    'lostcoast': ['hl2', 'platform', 'lostcoast'],
    'ep1': ['hl2', 'platform', 'episodic'],
    'ep2': ['hl2', 'platform', 'episodic', 'ep2'],
    'portal': ['hl2', 'platform', 'portal'],
}
# Profiles whose shaders may need the Anniversary override.
ANNIVERSARY_PROFILES = {'hl2', 'lostcoast', 'ep1', 'ep2', 'portal'}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def manifest_rows(apk, name):
    rows = []
    for line in apk.read(name).decode('ascii').splitlines():
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        digest, path = line.split(None, 1)
        if len(digest) != 64 or path.startswith('/') or '..' in path.split('/') or '\\' in path:
            raise SystemExit(f'unsafe manifest row in {name}: {line}')
        rows.append((digest, path))
    return rows


def verified_blob(apk, entry, digest):
    h = hashlib.sha256()
    with apk.open(entry) as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b''):
            h.update(chunk)
    if h.hexdigest() != digest:
        raise ValueError(f'blob {digest} does not match its content address')


def stage_tree(apk, manifest, dest, *, aliases=None, app_root=None):
    dest.mkdir(parents=True, exist_ok=True)
    for digest, path in manifest_rows(apk, manifest):
        entry = f'assets/sourcevr/v1/blobs/sha256/{digest}'
        target = dest / path
        target.parent.mkdir(parents=True, exist_ok=True)
        if aliases is not None:
            verified_blob(apk, entry, digest)
            aliases.append((str(target.relative_to(app_root)), entry))
            continue
        data = apk.read(entry)
        if sha256(data) != digest:
            raise SystemExit(f'blob {digest} does not match its content address')
        target.write_bytes(data)
    return len(manifest_rows(apk, manifest))


def vpk_entries(directory):
    """Yield (path, archive_index, offset, length, preload) from a VPK v1/v2 directory."""
    data = directory.read_bytes()
    signature, version, tree_size = struct.unpack_from('<III', data, 0)
    if signature != 0x55AA1234 or version not in (1, 2):
        raise ValueError('not a VPK directory')
    pos = 12 if version == 1 else 28

    def string():
        nonlocal pos
        end = data.index(b'\0', pos)
        value = data[pos:end].decode('latin-1')
        pos = end + 1
        return value

    tree_end = pos + tree_size
    while pos < tree_end:
        ext = string()
        if not ext:
            break
        while True:
            folder = string()
            if not folder:
                break
            while True:
                name = string()
                if not name:
                    break
                _crc, preload, index, offset, length, _term = struct.unpack_from('<IHHIIH', data, pos)
                pos += 18
                preload_bytes = data[pos:pos + preload]
                pos += preload
                full = (f'{folder}/' if folder != ' ' else '') + f'{name}.{ext}'
                yield full, index, offset, length, preload_bytes, tree_end


def dynamic_combos(hl2):
    """AnniversaryShaderOverride.probeDynamicCombos for lightmappedgeneric_ps20b."""
    directory = hl2 / 'hl2_misc_dir.vpk'
    if not directory.is_file():
        return None
    for path, index, offset, length, preload, tree_end in vpk_entries(directory):
        if path != 'shaders/fxc/lightmappedgeneric_ps20b.vcs':
            continue
        if index == 0x7FFF:
            body = directory.read_bytes()[tree_end + offset:tree_end + offset + length]
        else:
            with open(hl2 / f'hl2_misc_{index:03d}.vpk', 'rb') as archive:
                archive.seek(offset)
                body = archive.read(length)
        header = preload + body
        return struct.unpack_from('<I', header, 8)[0]
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--apk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True, help='New app tree directory')
    parser.add_argument('--game', choices=sorted(VR_LAYERS), default='hl2')
    parser.add_argument('--content', type=Path,
                        help='Steam game folder holding hl2/ and platform/ (for example '
                             '"~/Library/Application Support/Steam/steamapps/common/Half-Life 2")')
    parser.add_argument('--portal-content', type=Path, help='Steam Portal folder (holds portal/)')
    parser.add_argument('--pin', type=Path, default=HERE / 'sourcevr-0.1.28.json')
    parser.add_argument('--framework', type=Path, help='apktool framework cache (default: workspace cache)')
    parser.add_argument('--apk-assets', action='store_true', help='Read runtime overlays from the APK through checked aliases')
    parser.add_argument('--apk-libraries', action='store_true', help='Load the native graph from APK blobs in memory')
    args = parser.parse_args()
    pin = json.loads(args.pin.read_text())
    output = args.output.resolve()
    if output.exists():
        parser.error('Use a new output directory.')
    digest = hashlib.sha256()
    with open(args.apk, 'rb') as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b''):
            digest.update(chunk)
    if digest.hexdigest() != pin['sha256']:
        parser.error(f"APK must match the pinned {pin['asset']} release.")
    output.mkdir(parents=True)
    # Klepton identifies the app from a text manifest and apktool.yml.
    framework = args.framework or ROOT / 'workspace/quest-apktool-framework'
    subprocess.run(['apktool', 'd', '-s', '-f', '--no-assets', '-p', str(framework), '-o', str(output / 'decoded'),
                    str(args.apk)], check=True, stdout=subprocess.DEVNULL)
    for name in ('AndroidManifest.xml', 'apktool.yml'):
        shutil.move(output / 'decoded' / name, output / name)
    shutil.rmtree(output / 'decoded')
    (output / 'assets').mkdir()
    record = {'pin': pin, 'game': args.game, 'libraries': {}, 'staged': {}}
    aliases = []
    with zipfile.ZipFile(args.apk) as apk:
        libdir = output / 'lib/arm64-v8a'
        libdir.mkdir(parents=True)
        graph = [line.strip() for line in apk.read(f'assets/sourcevr/v1/native/{args.game}.load').decode().splitlines()
                 if line.strip() and not line.startswith('#')]
        if not graph[-1].endswith('/liblauncher.so'):
            raise SystemExit('native graph does not end with liblauncher.so')
        for entry in graph:
            parts = entry.split('/')
            if parts[:4] != ['sourcevr', 'v1', 'native', 'blobs'] or len(parts) != 6 or '..' in parts:
                raise SystemExit(f'unsafe native graph row: {entry}')
            if args.apk_libraries:
                verified_blob(apk, f'assets/{entry}', parts[4])
                aliases.append((f'lib/arm64-v8a/{parts[5]}', f'assets/{entry}'))
                record['libraries'][parts[5]] = parts[4]
                continue
            data = apk.read(f'assets/{entry}')
            if sha256(data) != parts[4]:
                raise SystemExit(f'{entry} does not match its content address')
            (libdir / parts[5]).write_bytes(data)
            record['libraries'][parts[5]] = parts[4]
        data_root = output / 'data/sourcevr_runtime_data/v1'
        overlay = data_root / 'overlay' / args.game
        options = {'aliases': aliases if args.apk_assets else None, 'app_root': output}
        record['staged']['overlay'] = stage_tree(apk, f'assets/sourcevr/v1/overlay/{args.game}.manifest', overlay, **options)
        vr_roots = []
        for layer in VR_LAYERS[args.game]:
            root = data_root / 'vr' / layer
            record['staged'][f'vr/{layer}'] = stage_tree(apk, f'assets/sourcevr/v1/vr/{layer}.manifest', root, **options)
            vr_roots.append(root)
    common = output / 'SourceVRPort/common'
    common.mkdir(parents=True)
    user = output / 'SourceVRPort/user'
    (user / args.game).mkdir(parents=True)
    sources = {}
    if args.content:
        for folder in ('hl2', 'platform', 'lostcoast', 'episodic', 'ep2'):
            sources[folder] = args.content.expanduser().resolve() / folder
    if args.portal_content:
        sources['portal'] = args.portal_content.expanduser().resolve() / 'portal'
    missing = []
    for folder in CONTENT[args.game]:
        source = sources.get(folder)
        if source and source.is_dir():
            (common / folder).symlink_to(source, target_is_directory=True)
        else:
            missing.append(folder)
    record['content'] = {name: str(path) for name, path in sources.items() if path.is_dir()}
    record['content_missing'] = missing
    # SharedContentMigration.ensurePrivateGameInfo: the private write root is
    # bootstrapped with a copy of the shared depot's gameinfo.txt. The engine
    # resolves -game against VALVE_GAME_PATH and mounts retail as shared depots.
    game_dir = {'ep1': 'episodic'}.get(args.game, args.game)
    depot_info = common / game_dir / 'gameinfo.txt'
    private_info = user / game_dir / 'gameinfo.txt'
    private_info.parent.mkdir(parents=True, exist_ok=True)
    if depot_info.is_file() and not private_info.exists():
        shutil.copyfile(depot_info, private_info)
    record['private_gameinfo'] = private_info.is_file()
    extras = [overlay]
    combos = dynamic_combos(common / 'hl2') if (common / 'hl2').is_dir() else None
    record['lightmappedgeneric_dynamic_combos'] = combos
    # AnniversaryShaderOverride.isRequired: the build computes 96 dynamic combos
    # for lightmappedgeneric_ps20b; the override is needed only when the
    # installed shaders disagree (combos > 0 and != 96). steam_legacy matches.
    if args.game in ANNIVERSARY_PROFILES and combos and combos != 96 and (overlay / 'anniversary').is_dir():
        extras.insert(0, overlay / 'anniversary')
    record['anniversary_shader_override'] = extras[0] != overlay
    env = {
        'APP_LIB_PATH': str(libdir),
        'EXTRAS_VPK_PATH': ','.join(str(p) for p in extras),
        'VR_CONTENT_PATH': ','.join(str(p) for p in vr_roots),
        'SOURCEVR_SHARED_CONTENT_PATH': str(common),
        'SOURCEVR_WRITE_GAME_PATH': str(user / args.game),
        "SOURCEVR_GAME": game_dir,
        'VALVE_GAME_PATH': str(user),
        'LANG': 'en_US',
    }
    record['env'] = env
    if aliases:
        for destination, source in aliases:
            if any(c in destination + source for c in '\t\r\n'):
                raise ValueError('Invalid APK alias path')
        (output / 'apk-aliases.tsv').write_text('threshold-runtime/apk-aliases-1\n' +
                                              ''.join(f'{destination}\t{source}\n' for destination, source in aliases))
    record['storage'] = {'assets': 'apk' if args.apk_assets else 'extracted',
                         'libraries': 'apk' if args.apk_libraries else 'extracted'}
    (output / 'quest-env').write_text(''.join(f'{k}={v}\n' for k, v in env.items()))
    (output / 'sourcevr-stage.json').write_text(json.dumps(record, indent=2) + '\n')
    print(json.dumps({'output': str(output), 'libraries': len(record['libraries']), 'staged': record['staged'],
                      'content_missing': missing, 'anniversary_shader_override': record['anniversary_shader_override']}))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
