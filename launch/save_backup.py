# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""Back up the saves of Android games, on this Mac and optionally in iCloud Drive.

A game's android/steam/<id>.json names what to copy under "saves"; nothing else is ever copied:

  files       patterns for save files, relative to the game's data folder
  settings    an Android settings file, copied entry by entry
  leave_out   patterns for entries to skip; anything that looks like a sign-in is always skipped

A backup is one zip named <time>_<digest>.zip, so the newest one can be recognised without opening
(and downloading) it. With iCloud Drive on, the digest both sides last agreed on is remembered:
when only one side has changed since, that side is used, and when both have, the player chooses.
"""
import argparse
from datetime import datetime, timezone
import fnmatch
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys
import tempfile
import threading
import zipfile

KEEP = 10
LARGEST = 64 << 20
ICLOUD = 'Library/Mobile Documents/com~apple~CloudDocs'
NAME = re.compile(r'(\d{8}T\d{9}Z)_([0-9a-f]{16})\.zip')
PRIVATE = re.compile(r'auth|token|secret|passw|credential|session|user_?id|install(ation)?id|email', re.I)
ENTRY = re.compile(r'<(string|set)\b[^>]*?(?:/>|>.*?</\1>)|<(?:int|long|float|boolean)\b[^>]*?/>', re.S)
HEADER = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
BLOCKED = ('macOS is not letting this app use iCloud Drive. In System Settings, open Privacy & Security, then Files & Folders, '
           'and allow it for the app that starts the game (Steam, or Terminal)')
ERRORS = (OSError, ValueError, KeyError, zipfile.BadZipFile)


def support(home):
    return Path(home) / 'Library/Application Support/Threshold XR'


def icloud_enabled(home):
    try:
        return json.loads((support(home) / 'save-backups.json').read_text())['icloud'] is True
    except FileNotFoundError:
        return False


def set_icloud(home, enabled):
    if enabled and not (Path(home) / ICLOUD).is_dir():
        raise ValueError('iCloud Drive is not turned on for this Mac. Turn it on in System Settings, then try again')
    if enabled:
        within(10, lambda: os.listdir(Path(home) / ICLOUD))
    write(support(home) / 'save-backups.json', (json.dumps({'icloud': enabled}) + '\n').encode())


def write(path, data):
    """Replace a file in one step, so nothing ever sees half of it."""
    path.parent.mkdir(parents=True, exist_ok=True)
    handle, temporary = tempfile.mkstemp(prefix='.saving-', dir=path.parent)
    try:
        with os.fdopen(handle, 'wb') as file:
            file.write(data)
            file.flush()
            os.fsync(file.fileno())
        os.replace(temporary, path)
    except BaseException:
        Path(temporary).unlink(missing_ok=True)
        raise


def within(seconds, work):
    """The result of work, which must only read or add files: iCloud Drive can stop answering."""
    result = {}

    def call():
        try:
            result['value'] = work()
        except PermissionError:
            result['error'] = OSError(BLOCKED)
        except BaseException as error:
            result['error'] = error
    thread = threading.Thread(target=call, daemon=True)
    thread.start()
    thread.join(seconds)
    if thread.is_alive():
        raise OSError('iCloud Drive did not answer in time')
    if 'error' in result:
        raise result['error']
    return result['value']


def digest(files):
    total = hashlib.sha256()
    for name in sorted(files):
        total.update(f'{name}\0{len(files[name])}\0'.encode() + files[name])
    return total.hexdigest()[:16]


def entries(data):
    """The entries of an Android settings file as {name: its own text}."""
    text = data.decode()
    if re.sub(r'<\?xml.*?\?>|<map\s*/>|</?map>|\s', '', ENTRY.sub('', text), flags=re.S):
        raise ValueError('a settings file is not in the expected format')
    return {re.search(r'\bname="([^"]*)"', m[0])[1]: m[0] for m in ENTRY.finditer(text)}


def settings(items):
    return (HEADER + ''.join(f'    {items[k]}\n' for k in sorted(items)) + '</map>\n').encode()


def when(stamp):
    return datetime.strptime(stamp + '+0000', '%Y%m%dT%H%M%S%fZ%z').astimezone()


def spoken(moment):
    return f'{moment.day} {moment:%B %Y at %H:%M}'


def computer():
    try:
        name = subprocess.run(['/usr/sbin/scutil', '--get', 'ComputerName'], capture_output=True, text=True).stdout.strip()
    except OSError:
        name = ''
    return name or 'another Mac'


def ask(title, mine, theirs):
    """'mac', 'icloud', or None if nobody answered."""
    if os.environ.get('TXR_NO_DIALOG'):
        return None
    text = (f'{title} has different progress on this Mac and in iCloud Drive.\n\nThis Mac: {mine}\niCloud Drive: {theirs}\n\n'
            'Which do you want to play? The other is kept as a backup.')
    script = ('on run argv\nset r to display dialog (item 1 of argv) with title "Threshold XR" buttons '
              '{"Use iCloud Drive", "Use This Mac"} giving up after 120\nreturn button returned of r\nend run')
    result = subprocess.run(['/usr/bin/osascript', '-e', script, text], capture_output=True, text=True).stdout.strip()
    return {'Use iCloud Drive': 'icloud', 'Use This Mac': 'mac'}.get(result)


class Store:
    """A folder of backups."""

    def __init__(self, folder):
        self.folder = Path(folder)

    def list(self):
        """(time, digest, path), oldest first."""
        found = [(NAME.fullmatch(p.name), p) for p in self.folder.iterdir()] if self.folder.is_dir() else []
        return sorted((m[1], m[2], p) for m, p in found if m)

    def newest(self):
        return (self.list() or [None])[-1]

    def add(self, name, data):
        write(self.folder / name, data)
        for _, _, path in self.list()[:-KEEP]:
            path.unlink(missing_ok=True)


class Saves:
    def __init__(self, home, game, icloud=None, ask=ask, clock=lambda: datetime.now(timezone.utc)):
        self.game, self.rules, self.ask, self.clock = game, game['saves'], ask, clock
        self.root = support(home) / 'AppData' / game['package']
        self.local = Store(support(home) / 'Backups/Saves' / game['id'])
        self.agreed_file = self.local.folder / 'icloud.json'
        enabled = icloud_enabled(home) if icloud is None else icloud
        self.cloud = Store(Path(home) / ICLOUD / 'Threshold XR/Saves' / game['id']) if enabled else None

    # The live save

    def wanted(self, name):
        return name == self.rules.get('settings') or any(
            PurePosixPath(name).match(p) and name.count('/') == p.count('/') for p in self.rules['files'])

    def private(self, entry):
        return bool(PRIVATE.search(entry)) or any(fnmatch.fnmatchcase(entry, p) for p in self.rules.get('leave_out', []))

    def live(self):
        found = [p for pattern in self.rules['files'] for p in self.root.glob(pattern)]
        files = {p.relative_to(self.root).as_posix(): p.read_bytes() for p in found if p.is_file() and not p.is_symlink()}
        path = self.rules.get('settings')
        if path and (self.root / path).is_file():
            kept = {k: v for k, v in entries((self.root / path).read_bytes()).items() if not self.private(k)}
            if kept:
                files[path] = settings(kept)
        return files

    def put(self, files):
        """Make the live save match these files; sign-ins and other skipped settings stay as they are."""
        for name in set(self.live()) - set(files) - {self.rules.get('settings')}:
            (self.root / name).unlink()
        for name, data in files.items():
            if name == self.rules.get('settings'):
                mine = entries((self.root / name).read_bytes()) if (self.root / name).is_file() else {}
                data = settings({**{k: v for k, v in mine.items() if self.private(k)}, **entries(data)})
            write(self.root / name, data)
        if digest(self.live()) != digest(files):
            raise ValueError('the restored save does not match its backup')

    # Backups

    def pack(self, files):
        now = self.clock().astimezone(timezone.utc)
        stamp = now.strftime('%Y%m%dT%H%M%S') + f'{now.microsecond // 1000:03}Z'
        data = io.BytesIO()
        with zipfile.ZipFile(data, 'w', zipfile.ZIP_DEFLATED) as archive:
            archive.writestr('backup.json', json.dumps({'game': self.game['id'], 'title': self.game['title'], 'mac': computer()}))
            for name in sorted(files):
                archive.writestr('save/' + name, files[name])
        return f'{stamp}_{digest(files)}.zip', data.getvalue()

    def unpack(self, name, data):
        """The files in a backup and the Mac it came from; anything unexpected in it is an error."""
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            if sum(i.file_size for i in archive.infolist()) > LARGEST:
                raise ValueError(f'the backup {name} is too large')
            about = json.loads(archive.read('backup.json'))
            files = {n[len('save/'):]: archive.read(n) for n in archive.namelist() if n != 'backup.json'}
        if about.get('game') != self.game['id'] or digest(files) != NAME.fullmatch(name)[2] or not all(
                self.wanted(n) and '..' not in n.split('/') for n in files):
            raise ValueError(f'the backup {name} is damaged')
        return files, str(about.get('mac', 'another Mac'))

    def backup(self):
        """Back up the live save here if it has changed; returns its digest, or None without a save."""
        files = self.live()
        if not files:
            return None
        current, newest = digest(files), self.local.newest()
        if not newest or newest[1] != current:
            self.local.add(*self.pack(files))
        return current

    def restore(self, name, data):
        """Put a backup back, keeping the present save as a backup first."""
        files, _ = self.unpack(name, data)
        self.backup()
        before = self.live()
        try:
            self.put(files)
        except BaseException:
            self.put(before)
            raise

    # iCloud Drive

    def agreed(self):
        try:
            return json.loads(self.agreed_file.read_text())['digest']
        except (FileNotFoundError, ValueError, KeyError):
            return None

    def agree(self, value):
        write(self.agreed_file, (json.dumps({'digest': value}) + '\n').encode())

    def before_start(self):
        """Back up, then bring in newer progress from iCloud Drive. Returns what happened, for the log."""
        mine = self.backup()
        newest = within(10, self.cloud.newest) if self.cloud else None
        if not newest or (mine and newest[1] == self.agreed()):
            return None
        stamp, theirs, path = newest
        if theirs == mine:
            self.agree(mine)
            return None
        data = within(20, path.read_bytes)
        _, mac = self.unpack(path.name, data)
        if mine not in (None, self.agreed()):
            latest = max((self.root / n).stat().st_mtime for n in self.live())
            choice = self.ask(self.game['title'], spoken(datetime.fromtimestamp(latest)), f'{spoken(when(stamp))}, from {mac}')
            if choice != 'icloud':
                self.local.add(path.name, data)
                if choice == 'mac':
                    self.agree(theirs)  # seen and passed over; ours is uploaded after the game
                return 'kept the save on this Mac'
        self.restore(path.name, data)
        self.agree(theirs)
        return f'using newer progress from iCloud Drive ({mac})'

    def after_exit(self):
        mine = self.backup()
        if not self.cloud or not mine:
            return None
        newest = within(10, self.cloud.newest)
        if newest and newest[1] not in (mine, self.agreed()):
            return 'iCloud Drive has progress from another Mac; the next start asks which to use'
        if not newest or newest[1] != mine:
            name, data = self.pack(self.live())
            within(20, lambda: self.cloud.add(name, data))
        self.agree(mine)
        return 'saved to iCloud Drive'


def main(argv=None, home=None, runtime=None):
    import android_steam
    from threshold_run import running
    home, runtime = home or Path.home(), runtime or Path(__file__).resolve().parent.parent
    games = {g['id']: g for g in android_steam.games(runtime) if 'saves' in g}
    parser = argparse.ArgumentParser(prog='threshold-saves', description='Backups of game saves.')
    commands = parser.add_subparsers(dest='command')
    commands.add_parser('list', help='show the backups (the default)').add_argument('--json', action='store_true')
    commands.add_parser('backup', help='back up every game now')
    put = commands.add_parser('restore', help='go back to an earlier save; the present one is backed up first')
    put.add_argument('game', choices=sorted(games))
    put.add_argument('backup', help='its number in the list, or its file name')
    commands.add_parser('icloud', help='keep the backups in iCloud Drive too').add_argument('state', choices=('on', 'off'))
    a = parser.parse_args(argv)
    try:
        if a.command in ('restore', 'backup', 'icloud') and running('quest_host'):
            raise ValueError('quit the game first')
        if a.command == 'icloud':
            set_icloud(home, a.state == 'on')
            print('Backups are now kept in iCloud Drive too, in Threshold XR/Saves.' if a.state == 'on'
                  else 'Backups now stay on this Mac. Copies already in iCloud Drive were left there.')
        if getattr(a, 'json', False):
            print(json.dumps({'icloud': icloud_enabled(home), 'games': [
                {'id': g['id'], 'appid': g['appid'], 'backups': [
                    {'name': path.name, 'time': when(stamp).astimezone(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')}
                    for stamp, _, path in Saves(home, g, icloud=False).local.list()[::-1]]} for g in games.values()]}))
            return 0
        for game in games.values():
            saves = Saves(home, game)
            if a.command in ('backup', 'icloud'):
                note = saves.after_exit()
                if note:
                    print(f'{game["title"]}: {note}')
            backups = saves.local.list()[::-1]
            if a.command == 'restore' and game['id'] == a.game:
                found = next((b for i, b in enumerate(backups, 1) if a.backup in (str(i), b[2].name)), None)
                if not found:
                    raise ValueError(f'{game["title"]} has no backup {a.backup}')
                stamp, _, path = found
                saves.restore(path.name, path.read_bytes())
                print(f'{game["title"]} is back to {spoken(when(stamp))}.')
            elif a.command in (None, 'list', 'backup'):
                print(f'{game["title"]} ({game["id"]})' + ('' if backups else ': no backups yet'))
                for number, (stamp, _, _) in enumerate(backups, 1):
                    print(f'  {number}. {spoken(when(stamp))}')
    except ERRORS as error:
        print(f'threshold-saves: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
