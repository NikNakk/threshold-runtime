#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Stage native hosts and runtime tools. Players' profiles, APKs and saves are excluded."""
import argparse
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parent.parent


def stage(prefix, android_host, linux_host):
    prefix = Path(prefix).resolve()
    if prefix == ROOT or ROOT.is_relative_to(prefix):
        raise ValueError('Use an isolated staging prefix')
    files = {'bin/quest_host': Path(android_host), 'bin/alyx_host': Path(linux_host),
             'bin/threshold-run': ROOT / 'bin/threshold-run', 'bin/threshold-saves': ROOT / 'bin/threshold-saves',
             'android/prepare-sourcevr.py': ROOT / 'android/prepare-sourcevr.py',
             'android/sourcevr-0.1.28.json': ROOT / 'android/sourcevr-0.1.28.json'}
    for name in ('threshold_run.py', 'managed_stack.py', 'package_backend.py', 'run_report.py',
                 'steam_install.py', 'android_steam.py', 'save_backup.py', 'default_components.json'):
        files['launch/' + name] = ROOT / 'launch' / name
    files['linux/alyx/profile.json'] = ROOT / 'profiles/alyx.json'  # for Steam; kept out of the list of profiles
    for name in ('apk_metadata.py', 'quest_import.py', 'quest_pin.py', 'quest_storage.py', 'apk_inspection.py'):
        files['android/tools/' + name] = ROOT / 'android/tools' / name
    for name in ('steam.json', 'system-libraries.json', 'vr_fidelity_levels_override.csv', 'fetch_system_libraries.py'):
        files['linux/alyx/' + name] = ROOT / 'linux/alyx' / name
    for name in ('compatibilitytool.vdf', 'toolmanifest.vdf', 'run'):
        files['steam-tool/' + name] = ROOT / 'steam-tool' / name
    for source in sorted((ROOT / 'android/steam').glob('*.json')):
        files['android/steam/' + source.name] = source
    for name, source in {'LICENSE': 'LICENSE', 'NOTICE.md': 'NOTICE.md', 'VeRantyx-LICENSE': 'linux/LICENSE.VeRantyx',
                         'VeRantyx-THIRD_PARTY_NOTICES.md': 'linux/THIRD_PARTY_NOTICES.VeRantyx.md',
                         'OpenVR-LICENSE': 'linux/vrruntime/openvr/LICENSE',
                         'ALVR-hand_skeleton.inc': 'linux/vrruntime/hand_skeleton_alvr.inc'}.items():
        files['licenses/' + name] = ROOT / source
    for name, source in files.items():
        target = prefix / name
        if target.exists():
            # The release script has already copied the main licence and notice.
            if name.startswith('licenses/') and target.read_bytes() == source.read_bytes():
                continue
            raise FileExistsError(target)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    for name in ('quest_host', 'alyx_host', 'threshold-run'):
        if not (prefix / 'bin' / name).stat().st_mode & 0o111:
            raise ValueError(f'Host/runner must be executable: {name}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prefix', type=Path, required=True)
    parser.add_argument('--android-host', type=Path, required=True)
    parser.add_argument('--linux-host', type=Path, required=True)
    args = parser.parse_args()
    stage(args.prefix, args.android_host, args.linux_host)
