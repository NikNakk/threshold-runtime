# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""Run the Android version of a game from the folder Steam installed.

android/steam/<id>.json describes each game. The APK stays where Steam put it. What the host needs
unpacked is prepared once in Threshold XR's own folder, and again when Steam updates the game.
Saves are kept apart from both, so an update or a reinstall leaves them alone.
"""
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile

import steam_install

TOOL = 'Threshold XR (Android version)'


def load_game(runtime, identifier):
    path = Path(runtime) / 'android/steam' / f'{identifier}.json'
    return {**json.loads(path.read_text()), 'id': identifier} if path.is_file() else None


def games(runtime):
    return [load_game(runtime, p.stem) for p in sorted((Path(runtime) / 'android/steam').glob('*.json'))]


def support(home):
    return Path(home) / 'Library/Application Support/Threshold XR'


def problems(game, root):
    found = []
    if steam_install.check_installed(game, game['title'], TOOL, 'Android', root, found):
        if not (Path(root) / game['apk']).is_file():
            found.append(f'{game["title"]} is incomplete: {game["apk"]} is missing. In Steam, verify its files')
    return found


def importer(runtime):
    folder = str(Path(runtime) / 'android/tools')
    if folder not in sys.path:
        sys.path.insert(0, folder)
    import quest_import
    return quest_import


def source_of(apk):
    stat = Path(apk).stat()
    return {'apk': str(apk), 'bytes': stat.st_size, 'mtime_ns': stat.st_mtime_ns}


def prepared(folder, apk):
    """What was prepared from this exact file, or None."""
    try:
        record = json.loads((folder / 'prepared.json').read_text())
    except (OSError, ValueError):
        return None
    return record if record.get('source') == source_of(apk) and (folder / 'app').is_dir() else None


def prepare(runtime, home, game, root, announce=lambda: None):
    """Unpack the game if this version has not been unpacked yet."""
    quest = importer(runtime)
    apk = Path(root).resolve() / game['apk']
    folder = support(home) / 'SteamGames' / game['id']
    record = prepared(folder, apk)
    if record:
        return folder, record
    announce()
    source = source_of(apk)
    info = quest.inspect(apk)
    if not info['supported']:
        raise ValueError(f'this version of {game["title"]} cannot run yet: ' + '; '.join(info['problems']))
    if info['package'] != game['package']:
        raise ValueError(f'{apk} is not {game["title"]}')
    if not shutil.which('apktool'):
        raise ValueError(f'{game["title"]} needs apktool to be set up. Install it with Homebrew: brew install apktool')
    folder.parent.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f'.{game["id"]}-', dir=folder.parent))
    try:
        adapter = next(a for a in quest.ADAPTERS if a.id == info['adapter'])
        options = adapter.prepare(apk, work / 'pin.json', work / 'app', None, None, None)
        record = {'source': source, 'info': info, 'options': options}
        (work / 'prepared.json').write_text(json.dumps(record, indent=2) + '\n')
        old = work / 'old'
        if folder.exists():
            os.rename(folder, old)  # it only holds what this function wrote for the previous version
        os.rename(work, folder)
        shutil.rmtree(folder / old.name, ignore_errors=True)
    except BaseException:
        shutil.rmtree(work, ignore_errors=True)
        raise
    return folder, record


def profile(runtime, home, game, root, folder, record):
    quest = importer(runtime)
    result = quest.profile_for(record['info'], Path(root).resolve() / game['apk'], folder / 'pin.json', folder / 'app',
                               game['id'], {**record['options'], 'title': game['title']}, {})
    result['subtitle'] = 'Android version from Steam'
    # The file was checked when it was prepared, and its size and date have not changed since.
    result['android'].update(verify_apk=False, userdata=str(support(home) / 'AppData' / game['package']))
    result['environment'].update({'QXR_STEAM_APP_ID': str(game['appid'])}, **game.get('environment', {}))
    result.pop('preparation')
    result['_path'] = str(Path(runtime) / 'android/steam' / f'{game["id"]}.json')
    return result
