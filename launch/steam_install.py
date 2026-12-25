# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""Run a Linux guest from the folder Steam installed, instead of a prepared copy.

linux/<profile id>/steam.json describes the game: its app and Linux depot, where its ARM64
libraries are, and files that a run replaces and puts back. The library folder the host needs
is made of links inside the run folder, so a game update never leaves it out of date.
"""
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess

TOOL = 'Threshold XR (Linux version)'


def load_game(runtime, profile_id):
    path = Path(runtime) / 'linux' / profile_id / 'steam.json'
    if not path.is_file():
        return None
    return {**json.loads(path.read_text()), '_dir': str(path.parent)}


def system_library_dir(home, profile_id):
    return Path(home) / 'Library/Application Support/Threshold XR/GuestLibraries' / profile_id


def sha256(path):
    digest = hashlib.sha256()
    with Path(path).open('rb') as file:
        for block in iter(lambda: file.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def soname(path):
    """DT_SONAME of a 64-bit little-endian ELF library, or None."""
    data = Path(path).read_bytes()
    if data[:6] != b'\x7fELF\x02\x01':
        return None
    offset, count = struct.unpack_from('<Q', data, 32)[0], struct.unpack_from('<H', data, 56)[0]
    segments = [struct.unpack_from('<IIQQQQQQ', data, offset + 56 * i) for i in range(count)]
    dynamic = next((s for s in segments if s[0] == 2), None)
    if not dynamic:
        return None
    tags = {}
    for at in range(dynamic[2], dynamic[2] + dynamic[5], 16):
        tag, value = struct.unpack_from('<qQ', data, at)
        if tag == 0:
            break
        tags.setdefault(tag, value)
    if 14 not in tags or 5 not in tags:
        return None
    strings = next((s[2] + tags[5] - s[3] for s in segments if s[0] == 1 and s[3] <= tags[5] < s[3] + s[5]), None)
    if strings is None:
        return None
    start = strings + tags[14]
    return data[start:data.index(b'\0', start)].decode()


def library_links(directories, replaced=()):
    """Library name -> file. A real file name beats an alias, and earlier directories beat later ones."""
    files, aliases = {}, {}
    for directory in directories:
        for path in sorted(Path(directory).glob('*.so*')):
            if not path.is_file() or path.name in replaced:
                continue
            with path.open('rb') as file:
                if file.read(4) != b'\x7fELF':
                    continue
            files.setdefault(path.name, path)
            for name in (soname(path), path.name.split('.so')[0] + '.so'):
                if name and '/' not in name:
                    aliases.setdefault(name, path)
    return {**aliases, **files}


def manifest_state(root, appid):
    """(state flags, installed depots) from Steam's record beside the install, or None."""
    try:
        text = (Path(root).parents[1] / f'appmanifest_{appid}.acf').read_text(errors='replace')
    except (OSError, IndexError):
        return None
    flags = re.search(r'"StateFlags"\s+"(\d+)"', text)
    depots = re.search(r'"InstalledDepots"\s*\{(.*?)\n\t\}', text, re.S)
    return int(flags.group(1)) if flags else 0, re.findall(r'\n\t\t"(\d+)"', depots.group(1)) if depots else []


def app_profile(runtime, appid):
    """The profile id of the Linux game with this Steam app ID, or None."""
    return next((p.parent.name for p in sorted((Path(runtime) / 'linux').glob('*/steam.json'))
                 if str(json.loads(p.read_text())['appid']) == str(appid)), None)


def player_arguments(arguments, defaults):
    """The player's own launch options, without the publisher's and any KEY=VALUE settings."""
    kept, items = [], list(arguments)
    while items:
        default = next((d for d in defaults if items[:len(d)] == d), None)
        if default:
            del items[:len(default)]
        else:
            item = items.pop(0)
            if item != '%command%' and not re.match(r'[A-Za-z_][A-Za-z0-9_]*=', item):
                kept.append(item)
    return kept


def check_installed(game, title, tool, platform, root, problems):
    """Whether Steam has finished installing the version for this platform."""
    state = manifest_state(root, game['appid'])
    if state is None:
        problems.append(f'{root} is not a Steam install of {title}')
        return False
    flags, depots = state
    if game['depot'] not in depots:
        problems.append(f'Steam has not installed the {platform} version of {title}. In Steam, open its Properties, '
                        f'choose "{tool}" under Compatibility, then press Play to download it')
        return False
    if not flags & 4 or flags & 2:
        problems.append(f'Steam is still updating {title}; try again when the download has finished')
        return False
    return True


def check(game, title, root, host, libraries, problems):
    """Say what is wrong with this install in terms a player can act on."""
    root = Path(root)
    if not check_installed(game, title, TOOL, 'Linux', root, problems):
        return
    version = root / game['version_file']
    if not version.is_file():
        problems.append(f'{title} is incomplete: {game["version_file"]} is missing. In Steam, verify its files')
    else:
        checked = subprocess.run([str(host), '--check-renderer', str(version)], capture_output=True, text=True).returncode
        if checked == 3:
            problems.append(f'Valve has updated {title} and this version of threshold-runtime does not support the new '
                            'release yet. Check for an update to Threshold XR')
        elif checked:
            problems.append(f'this native host is too old to run {title} from Steam; update threshold-runtime')
    expected = json.loads((Path(game['_dir']) / game['system_libraries']).read_text())['libraries']
    missing = [name for name in expected if not (Path(libraries) / name).is_file()]
    if missing:
        problems.append(f'{len(missing)} of the {len(expected)} support libraries for {title} are missing from {libraries}')
    elif any(sha256(Path(libraries) / name) != digest for name, digest in expected.items()):
        problems.append(f'the support libraries for {title} in {libraries} are damaged or from another version')


def prepare(section, out):
    game, root = section['steam'], Path(section['root'])
    target = Path(out) / 'state/guest-libs'
    target.mkdir(parents=True)
    links = library_links([*(root / d for d in game['library_dirs']), section['system_libs']], game['replaced_libraries'])
    for name, path in links.items():
        (target / name).symlink_to(path)
    (target / 'libraries.json').write_text(json.dumps({k: str(v) for k, v in sorted(links.items())}, indent=2) + '\n')
