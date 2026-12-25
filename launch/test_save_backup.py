#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""Tests for backing up and restoring game saves.

  python3 launch/test_save_backup.py
"""
import contextlib
from datetime import datetime, timedelta, timezone
import io
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time
import unittest
from unittest import mock
import zipfile

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE))
import android_steam
import save_backup as sb
import threshold_run as tr

PREFS = 'shared_prefs/demo.xml'
GAME = {'id': 'demo', 'title': 'Demo', 'package': 'com.demo',
        'saves': {'files': ['files/*.dat'], 'settings': PREFS, 'leave_out': ['unity.*']}}


def prefs(**items):
    return sb.settings({k: f'<string name="{k}">{v}</string>' for k, v in items.items()})


class Mac:
    """One Mac's home folder. Macs given the same cloud folder share iCloud Drive."""

    def __init__(self, test, name, cloud=None):
        self.test, self.home, self.answer, self.asked = test, test.dir / name, None, []
        self.root = self.home / 'Library/Application Support/Threshold XR/AppData/com.demo'
        self.root.mkdir(parents=True)
        self.icloud = cloud is not None
        if self.icloud:
            (self.home / sb.ICLOUD).parent.mkdir(parents=True)
            (self.home / sb.ICLOUD).symlink_to(cloud)

    def saves(self):
        def ask(*args):
            self.asked.append(args)
            return self.answer
        return sb.Saves(self.home, GAME, self.icloud, ask, self.test.clock)

    def write(self, text, name='files/progress.dat'):
        sb.write(self.root / name, text.encode())

    def read(self, name='files/progress.dat'):
        path = self.root / name
        return path.read_text() if path.exists() else None

    def play(self, text):
        """A whole session that ends with this progress."""
        note = self.saves().before_start()
        self.started_with = self.read()
        self.write(text)
        self.saves().after_exit()
        return note


class Base(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix='save-backup-test-')).resolve()
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.now = datetime(2026, 1, 1, tzinfo=timezone.utc)
        self.cloud = self.dir / 'cloud'
        self.cloud.mkdir()

    def clock(self):
        self.now += timedelta(minutes=1)
        return self.now


class Local(Base):
    def test_only_changes_are_backed_up_and_the_last_ten_are_kept(self):
        mac = Mac(self, 'a')
        self.assertIsNone(mac.saves().backup())
        self.assertEqual(mac.saves().local.list(), [])
        for i in range(12):
            mac.write(f'level {i}')
            mac.saves().backup()
            mac.saves().backup()
        backups = mac.saves().local.list()
        self.assertEqual(len(backups), 10)
        contents = [mac.saves().unpack(p.name, p.read_bytes())[0]['files/progress.dat'] for _, _, p in backups]
        self.assertEqual(contents, [f'level {i}'.encode() for i in range(2, 12)])

    def test_sign_ins_and_unlisted_files_are_never_copied(self):
        mac = Mac(self, 'a', self.cloud)
        mac.write('level 1')
        mac.write('SECRET1', 'files/Modio/user.json')
        mac.write('SECRET2', 'files/deeper/other.dat')
        mac.write(prefs(score='5', STEAM_AUTH_KEY='SECRET3', ModToken='SECRET4', **{'unity.x': 'SECRET5'}).decode(), PREFS)
        mac.saves().after_exit()
        for store in (mac.saves().local, mac.saves().cloud):
            (_, _, path), = store.list()
            with zipfile.ZipFile(path) as z:
                self.assertEqual(sorted(z.namelist()), ['backup.json', 'save/files/progress.dat', 'save/' + PREFS])
                self.assertNotIn(b'SECRET', b''.join(z.read(n) for n in z.namelist()))
                self.assertIn(b'score', z.read('save/' + PREFS))

    def test_restore_goes_back_keeps_sign_ins_and_can_be_undone(self):
        mac = Mac(self, 'a')
        mac.write('level 1')
        mac.write(prefs(score='1', STEAM_AUTH_KEY='old').decode(), PREFS)
        mac.saves().backup()
        mac.write('level 2')
        mac.write('extra', 'files/second.dat')
        mac.write(prefs(score='2', STEAM_AUTH_KEY='new').decode(), PREFS)
        first = mac.saves().local.list()[0][2]
        mac.saves().restore(first.name, first.read_bytes())
        self.assertEqual((mac.read(), mac.read('files/second.dat')), ('level 1', None))
        self.assertEqual(mac.read(PREFS), prefs(score='1', STEAM_AUTH_KEY='new').decode())
        newest = mac.saves().local.newest()[2]
        mac.saves().restore(newest.name, newest.read_bytes())
        self.assertEqual((mac.read(), mac.read('files/second.dat')), ('level 2', 'extra'))

    def command(self, mac, *arguments):
        out = io.StringIO()
        game = {**GAME, 'appid': 7}
        with mock.patch.object(android_steam, 'games', return_value=[game]), \
                mock.patch.object(tr, 'running', return_value=False), contextlib.redirect_stdout(out):
            self.assertEqual(sb.main(list(arguments), mac.home, self.dir), 0)
        return out.getvalue()

    def test_threshold_xr_can_list_and_restore_by_name(self):
        mac = Mac(self, 'a')
        self.assertEqual(json.loads(self.command(mac, 'list', '--json')),
                         {'icloud': False, 'games': [{'id': 'demo', 'appid': 7, 'backups': []}]})
        for text in ('level 1', 'level 2'):
            mac.write(text)
            mac.saves().backup()
        backups = json.loads(self.command(mac, 'list', '--json'))['games'][0]['backups']
        self.assertEqual([b['time'] for b in backups], ['2026-01-01T00:02:00Z', '2026-01-01T00:01:00Z'])
        self.command(mac, 'restore', 'demo', backups[1]['name'])
        self.assertEqual(mac.read(), 'level 1')

    def test_damaged_or_unexpected_backups_change_nothing(self):
        mac = Mac(self, 'a')
        mac.write('level 1')
        saves = mac.saves()
        name, data = saves.pack(saves.live())
        cases = [(name, data[:-30]), (name.replace(name[20:24], 'ffff'), data)]
        for files in ({'files/../../x.dat': b'x'}, {'other/x.dat': b'x'}):
            cases.append(saves.pack(files))
        mac.write('level 2')
        for case in cases:
            with self.assertRaises(sb.ERRORS):
                saves.restore(*case)
            self.assertEqual(mac.read(), 'level 2')

    def test_a_failed_restore_puts_the_present_save_back(self):
        mac = Mac(self, 'a')
        mac.write('level 1')
        saves = mac.saves()
        old = saves.pack(saves.live())
        mac.write('level 2')
        real, calls = sb.write, []

        def failing(path, data):
            if path.name == 'progress.dat' and not calls:
                calls.append(1)
                real(path, b'half')
                raise OSError('disk full')
            real(path, data)
        with mock.patch.object(sb, 'write', failing), self.assertRaisesRegex(OSError, 'disk full'):
            saves.restore(*old)
        self.assertEqual(mac.read(), 'level 2')

    def test_settings_in_an_unknown_format_are_refused(self):
        self.assertEqual(sb.entries(b"<?xml version='1.0'?>\n<map />"), {})
        multi = '<set name="s"><string>a</string></set>'
        self.assertEqual(sb.entries(f'<map>{multi}<int name="n" value="1" /></map>'.encode()),
                         {'s': multi, 'n': '<int name="n" value="1" />'})
        with self.assertRaises(ValueError):
            sb.entries(b'<map><blob name="x"/></map>')


class TwoMacs(Base):
    def setUp(self):
        super().setUp()
        self.a, self.b = Mac(self, 'a', self.cloud), Mac(self, 'b', self.cloud)

    def test_progress_follows_the_player_without_questions(self):
        self.a.play('level 1')
        self.assertIn('newer progress', self.b.play('level 2'))
        self.assertEqual(self.b.started_with, 'level 1')
        self.a.play('level 3')
        self.assertEqual(self.a.started_with, 'level 2')
        self.assertIsNone(self.a.play('level 4'))
        self.assertEqual(self.a.started_with, 'level 3')
        self.assertEqual(self.a.asked + self.b.asked, [])

    def clash(self, answer):
        self.a.play('level 1')
        self.b.play('level 2')
        self.a.write('elsewhere')  # played here without seeing level 2
        self.a.answer = answer
        self.a.play('after')
        self.assertEqual(len(self.a.asked), 1)

    def kept(self, mac):
        return [mac.saves().unpack(p.name, p.read_bytes())[0]['files/progress.dat'].decode()
                for _, _, p in mac.saves().local.list()]

    def test_when_both_changed_the_player_can_take_icloud(self):
        self.clash('icloud')
        self.assertEqual(self.a.started_with, 'level 2')
        self.assertIn('elsewhere', self.kept(self.a))
        self.b.play('x')
        self.assertEqual((self.b.started_with, self.b.asked), ('after', []))

    def test_when_both_changed_the_player_can_keep_this_mac(self):
        self.clash('mac')
        self.assertEqual(self.a.started_with, 'elsewhere')
        self.assertIn('level 2', self.kept(self.a))
        self.a.play('more')
        self.assertEqual(len(self.a.asked), 1)
        self.b.play('x')
        self.assertEqual(self.b.started_with, 'more')

    def test_without_an_answer_nothing_is_replaced_and_it_asks_again(self):
        self.clash(None)
        self.assertEqual(self.a.started_with, 'elsewhere')
        self.assertEqual(self.b.saves().cloud.newest()[1], sb.digest({'files/progress.dat': b'level 2'}))
        self.a.play('more')
        self.assertEqual(len(self.a.asked), 2)

    def test_progress_that_arrives_during_a_game_is_not_buried(self):
        self.a.play('level 1')
        self.a.saves().before_start()
        self.b.play('level 2')
        self.a.write('level 1b')
        self.assertIn('asks which', self.a.saves().after_exit())
        self.assertEqual(self.a.saves().cloud.newest()[1], sb.digest({'files/progress.dat': b'level 2'}))

    def test_turning_it_on_with_progress_in_both_places_asks(self):
        self.a.play('level 1')
        self.b.write('older game')
        self.b.answer = 'mac'
        self.b.play('x')
        self.assertEqual((self.b.started_with, len(self.b.asked)), ('older game', 1))

    def test_a_lost_save_comes_back(self):
        self.a.play('level 1')
        shutil.rmtree(self.a.root)
        self.a.play('level 2')
        self.assertEqual((self.a.started_with, self.a.asked), ('level 1', []))

    def test_a_damaged_or_silent_icloud_leaves_the_save_alone(self):
        self.a.play('level 1')
        self.b.write('mine')
        path = self.b.saves().cloud.newest()[2]
        path.write_bytes(b'not a zip')
        with self.assertRaises(sb.ERRORS):
            self.b.saves().before_start()
        self.assertEqual(self.b.read(), 'mine')
        self.assertEqual(len(self.b.saves().local.list()), 1)
        with self.assertRaisesRegex(OSError, 'did not answer'):
            sb.within(.05, lambda: time.sleep(.5))


    def test_a_blocked_icloud_is_explained_and_not_turned_on(self):
        self.b.write('mine')
        self.cloud.chmod(0)
        self.addCleanup(self.cloud.chmod, 0o700)
        with self.assertRaisesRegex(OSError, 'Files & Folders'):
            sb.set_icloud(self.b.home, True)
        self.assertFalse(sb.icloud_enabled(self.b.home))
        with self.assertRaisesRegex(OSError, 'Files & Folders'):
            self.b.saves().after_exit()
        self.assertEqual(len(self.b.saves().local.list()), 1)


class Launcher(Base):
    def test_a_backup_problem_is_reported_and_the_game_still_starts(self):
        status = mock.Mock()
        saves = mock.Mock()
        saves.before_start.side_effect = OSError('disk full')
        with contextlib.redirect_stderr(io.StringIO()):
            tr.back_up(saves, 'before_start', status)
        status.emit.assert_called_once_with('save_problem', message='disk full')
        tr.back_up(None, 'after_exit', status)

    def test_every_described_game_says_what_to_save(self):
        for game in android_steam.games(HERE.parent):
            self.assertTrue(game['saves']['files'], game['id'])

    def test_commands(self):
        runtime = self.dir / 'runtime'
        (runtime / 'android/steam').mkdir(parents=True)
        (runtime / 'android/steam/demo.json').write_text(json.dumps({**GAME, 'id': None}))
        mac = Mac(self, 'a')

        def command(*arguments):
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err), mock.patch.object(tr, 'running', lambda name: self.busy):
                code = sb.main(list(arguments), mac.home, runtime)
            return code, out.getvalue() + err.getvalue()
        self.busy = False
        self.assertIn('no backups yet', command()[1])
        mac.write('level 1')
        self.assertIn('1. ', command('backup')[1])
        time.sleep(.01)
        mac.write('level 2')
        command('backup')
        self.assertEqual(command('restore', 'demo', '5')[0], 1)
        self.busy = True
        self.assertIn('quit the game', command('restore', 'demo', '2')[1])
        self.assertEqual(mac.read(), 'level 2')
        self.busy = False
        self.assertIn('is back to', command('restore', 'demo', '2')[1])
        self.assertEqual(mac.read(), 'level 1')
        self.assertFalse(sb.icloud_enabled(mac.home))
        self.assertIn('not turned on for this Mac', command('icloud', 'on')[1])
        self.assertFalse(sb.icloud_enabled(mac.home))
        (mac.home / sb.ICLOUD).mkdir(parents=True)
        self.assertIn('saved to iCloud Drive', command('icloud', 'on')[1])
        self.assertEqual(len(list((mac.home / sb.ICLOUD / 'Threshold XR/Saves/demo').glob('*.zip'))), 1)
        command('icloud', 'off')
        self.assertFalse(sb.icloud_enabled(mac.home))


if __name__ == '__main__':
    unittest.main()
