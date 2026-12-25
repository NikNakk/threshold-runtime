#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""Tests for running a guest from a Steam install, and for the Steam tool that starts it.

  python3 launch/test_steam_install.py
"""
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE))
import android_steam
import steam_install as si
import test_threshold_run as base

tr = base.tr
TOOL = HERE.parent / 'steam-tool/run'

def library(name=None):
    """A minimal ELF library, with a SONAME if given."""
    strings = b'\0' + (name or '').encode() + b'\0'
    dynamic = (struct.pack('<qQ', 14, 1) if name else b'') + struct.pack('<qQqQ', 5, 0x1000 + 176, 0, 0)
    size = 176 + len(strings) + len(dynamic)
    header = b'\x7fELF\x02\x01\x01' + bytes(9) + struct.pack('<HHIQQQIHHHHHH', 3, 183, 1, 0, 64, 0, 0, 64, 56, 2, 0, 0, 0)
    load = struct.pack('<IIQQQQQQ', 1, 5, 0, 0x1000, 0x1000, size, size, 0x1000)
    at = 176 + len(strings)
    return header + load + struct.pack('<IIQQQQQQ', 2, 4, at, 0x1000 + at, 0, len(dynamic), len(dynamic), 8) + strings + dynamic


class Libraries(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix='steam-install-test-'))
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)

    def test_names_come_from_files_sonames_and_plain_names(self):
        for folder in ('game', 'system'):
            (self.dir / folder).mkdir()
        (self.dir / 'game/libengine.so').write_bytes(library())
        (self.dir / 'game/libz.so.1').write_bytes(library('libz.so.1'))
        (self.dir / 'game/libskip.so').write_bytes(library('libskip.so'))
        (self.dir / 'game/libtext.so').write_text('not a library')
        (self.dir / 'system/libz.so.1.3.1').write_bytes(library('libz.so.1'))
        (self.dir / 'system/libssl.so.3').write_bytes(library('libssl.so.3'))
        links = si.library_links([self.dir / 'game', self.dir / 'system'], ['libskip.so'])
        self.assertEqual({k: str(v.relative_to(self.dir)) for k, v in links.items()}, {
            'libengine.so': 'game/libengine.so', 'libz.so.1': 'game/libz.so.1', 'libz.so': 'game/libz.so.1',
            'libz.so.1.3.1': 'system/libz.so.1.3.1', 'libssl.so.3': 'system/libssl.so.3', 'libssl.so': 'system/libssl.so.3'})


class SteamRun(unittest.TestCase):
    def setUp(self):
        self.f = base.Fixture()
        self.addCleanup(self.f.close)
        self.f.profile(restore_files=[])
        d = self.f.dir
        self.root = d / 'SteamLibrary/steamapps/common/Demo Game'
        (self.root / 'game/bin').mkdir(parents=True)
        (self.root / 'game/bin/librender.so').write_bytes(library())
        self.table = self.root / 'game/table.csv'
        self.table.write_text("the player's")
        self.libs = d / 'home/Library/Application Support/Threshold XR/GuestLibraries/demo'
        self.libs.mkdir(parents=True)
        (self.libs / 'libz.so.1').write_bytes(library('libz.so.1'))
        data = d / 'runtime/linux/demo'
        data.mkdir(parents=True)
        (data / 'table.csv').write_text('ours')
        (data / 'system.json').write_text(json.dumps({'libraries': {'libz.so.1': si.sha256(self.libs / 'libz.so.1')}}))
        (data / 'steam.json').write_text(json.dumps({
            'appid': 7, 'depot': '9', 'library_dirs': ['game/bin'], 'replaced_libraries': [],
            'version_file': 'game/bin/librender.so', 'run_files': {'game/table.csv': 'table.csv'},
            'system_libraries': 'system.json'}))
        # The stub host also answers --check-renderer, and keeps what the table said during the run.
        self.f.host.write_text('#!/bin/sh\nif [ "$1" = --check-renderer ]; then exit ${CHECK_RESULT:-0}; fi\n'
                               f'cat "{self.table}" > "$STUB_MARKER.table"\n' + base.STUB.split('\n', 1)[1])
        self.manifest()
        for p in (mock.patch.object(tr, 'RUNTIME', d / 'runtime'), mock.patch.object(tr, 'HOME', d / 'home')):
            p.start()
            self.addCleanup(p.stop)

    def manifest(self, flags=4, depot='9'):
        (self.root.parents[1] / 'appmanifest_7.acf').write_text(
            '"AppState"\n{\n\t"StateFlags"\t\t"%d"\n\t"InstalledDepots"\n\t{\n\t\t"%s"\n\t\t{\n\t\t\t"size"\t\t"1"\n\t\t}\n\t}\n}\n'
            % (flags, depot))

    def start(self, **env):
        with mock.patch.dict(os.environ, env):
            return self.f.run('demo', '--steam-install', str(self.root), '--no-record', '--output', str(self.f.dir / 'out'))

    def test_runs_from_the_steam_folder_and_puts_files_back(self):
        code, _, err = self.start()
        self.assertEqual((code, err), (0, ''))
        self.assertEqual(Path(f'{self.f.marker}.table').read_text(), 'ours')
        self.assertEqual(self.table.read_text(), "the player's")
        links = self.f.dir / 'out/state/guest-libs'
        self.assertEqual((links / 'librender.so').resolve(), (self.root / 'game/bin/librender.so').resolve())
        self.assertEqual((links / 'libz.so').resolve(), (self.libs / 'libz.so.1').resolve())
        self.assertIn(str(self.root.resolve()), Path(f'{self.f.marker}.args').read_text())

    def test_a_file_that_was_not_there_is_removed_again(self):
        self.table.unlink()
        self.assertEqual(self.start()[0], 0)
        self.assertEqual(Path(f'{self.f.marker}.table').read_text(), 'ours')
        self.assertFalse(self.table.exists())

    def test_problems_are_explained_and_nothing_starts(self):
        def windows():
            self.manifest(depot='8')

        def updating():
            self.manifest(flags=6)

        def damaged():
            (self.libs / 'libz.so.1').write_bytes(b'x')

        def missing():
            (self.libs / 'libz.so.1').unlink()

        cases = [(lambda: None, {'CHECK_RESULT': '3'}, 'does not support the new release'),
                 (lambda: None, {'CHECK_RESULT': '2'}, 'host is too old'),
                 (windows, {}, 'has not installed the Linux version'), (updating, {}, 'still updating'),
                 (damaged, {}, 'damaged'), (missing, {}, 'are missing from')]
        for change, env, message in cases:
            self.manifest()
            change()
            code, _, err = self.start(**env)
            self.assertEqual(code, 2, message)
            self.assertIn(message, err)
        self.assertFalse(self.f.marker.exists())
        self.assertEqual(self.table.read_text(), "the player's")

    def test_only_described_games_run_from_steam(self):
        shutil.rmtree(self.f.dir / 'runtime/linux/demo')
        code, _, err = self.start()
        self.assertEqual(code, 2)
        self.assertIn('cannot run from a Steam install', err)


class VulkanLoader(unittest.TestCase):
    def test_the_client_librarys_own_loader_is_used(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d).resolve()
            (d / 'share').mkdir()
            (d / 'lib').mkdir()
            manifest = d / 'share/openxr.json'
            manifest.write_text(json.dumps({'runtime': {'library_path': '../lib/libopenxr_monado.dylib'}}))
            self.assertEqual(tr.client_vulkan_loader(manifest, 'stack'), 'stack')
            (d / 'lib/libvulkan.1.dylib').write_text('')
            self.assertEqual(tr.client_vulkan_loader(manifest, 'stack'), d / 'lib/libvulkan.1.dylib')
            self.assertEqual(tr.client_vulkan_loader(d / 'none.json', 'stack'), 'stack')


class Running(unittest.TestCase):
    @unittest.skipUnless(shutil.which('clang'), 'needs clang')
    def test_a_program_that_started_us_counts_as_running(self):
        with tempfile.TemporaryDirectory() as d:
            source = 'int system(const char *); int main(int c, char **v) { return system(v[1]) != 0; }'
            subprocess.run(['clang', '-xc', '-', '-o', f'{d}/txrparent'], input=source, text=True, check=True)
            code = f'import sys; sys.path.insert(0, {str(HERE)!r}); import threshold_run as t; print(t.running("txrparent"))'
            out = subprocess.run([f'{d}/txrparent', shlex.join([sys.executable, '-Bc', code])], capture_output=True, text=True)
            self.assertEqual(out.stdout.strip(), 'True', out.stderr)


class PlayerArguments(unittest.TestCase):
    STEAM = ['-vr', '-steam', '-noasserts', '-nopassiveasserts', '+map', 'startup', '-vulkan']

    def test_alyx_keeps_only_the_players_own_options(self):
        with mock.patch.object(tr, 'RUNTIME', HERE.parent):
            self.assertEqual(tr.steam_app('546560', [*self.STEAM, 'MWXR_ALYX=native']), ('alyx', []))
            self.assertEqual(tr.steam_app('546560', [*self.STEAM, 'A=1', '%command%', '-novid', '+map', 'a1_intro']),
                             ('alyx', ['-novid', '+map', 'a1_intro']))

    def test_android_games_are_found_by_app_id_and_others_are_refused(self):
        with mock.patch.object(tr, 'RUNTIME', HERE.parent):
            self.assertEqual(tr.steam_app('617830', ['-x']), ('superhot-vr', []))
            self.assertEqual(tr.steam_app('1079800', []), ('pistol-whip', []))
            with self.assertRaisesRegex(tr.SteamProblems, 'choose a different tool'):
                tr.steam_app('620', [])


class AndroidSteam(unittest.TestCase):
    """The APK contents are stubbed here; android/tools has the tests for reading and unpacking one."""

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix='android-steam-test-')).resolve()
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.root = self.dir / 'steamapps/common/Demo'
        self.root.mkdir(parents=True)
        self.apk = self.root / 'demo.apk'
        self.apk.write_bytes(b'one')
        self.game = {'id': 'demo', 'appid': 7, 'depot': '9', 'title': 'Demo', 'apk': 'demo.apk', 'package': 'com.demo'}
        self.calls = 0
        self.package, self.supported, self.fail = 'com.demo', True, False
        test = self

        class Adapter:
            id = 'stub'

            @staticmethod
            def prepare(apk, pin, tree, *rest):
                test.calls += 1
                tree.mkdir()
                (tree / 'content').write_bytes(apk.read_bytes())
                if test.fail:
                    raise ValueError('disk full')
                pin.write_text(json.dumps({'app': 'com.demo'}))
                return {'files': [], 'environment': {}, 'component_defaults': {'zink': 'z'}}

        self.quest = android_steam.importer(HERE.parent)
        for p in (mock.patch.object(self.quest, 'ADAPTERS', (Adapter,)), mock.patch('shutil.which', lambda name: '/bin/' + name),
                  mock.patch.object(self.quest, 'inspect', lambda apk: {'supported': test.supported, 'problems': ['no OpenXR'],
                                    'package': test.package, 'adapter': 'stub', 'engine': 'Unity', 'title': 'x'})):
            p.start()
            self.addCleanup(p.stop)

    def prepare(self):
        return android_steam.prepare(HERE.parent, self.dir / 'home', self.game, self.root)

    def test_unpacked_once_and_again_after_an_update(self):
        folder, record = self.prepare()
        self.assertEqual(self.prepare(), (folder, record))
        self.assertEqual(self.calls, 1)
        self.apk.write_bytes(b'two!')
        self.assertEqual(self.prepare()[0], folder)
        self.assertEqual((self.calls, (folder / 'app/content').read_bytes()), (2, b'two!'))
        self.assertEqual([p.name for p in folder.parent.iterdir()], ['demo'])
        self.assertEqual(sorted(p.name for p in folder.iterdir()), ['app', 'pin.json', 'prepared.json'])

    def test_a_failure_leaves_the_previous_version_and_no_litter(self):
        folder, _ = self.prepare()
        self.apk.write_bytes(b'two!')
        self.fail = True
        with self.assertRaisesRegex(ValueError, 'disk full'):
            self.prepare()
        self.assertEqual((folder / 'app/content').read_bytes(), b'one')
        self.assertEqual([p.name for p in folder.parent.iterdir()], ['demo'])

    def test_other_or_unsupported_apps_are_refused(self):
        self.package = 'com.other'
        with self.assertRaisesRegex(ValueError, 'is not Demo'):
            self.prepare()
        self.package, self.supported = 'com.demo', False
        with self.assertRaisesRegex(ValueError, 'cannot run yet: no OpenXR'):
            self.prepare()
        self.assertEqual(self.calls, 0)

    def test_profile_uses_steams_apk_and_keeps_saves_apart(self):
        folder, record = self.prepare()
        p = android_steam.profile(HERE.parent, self.dir / 'home', self.game, self.root, folder, record)
        self.assertEqual((p['title'], p['guest'], p['android']['apk']), ('Demo', 'android', str(self.apk)))
        self.assertTrue(p['android']['userdata'].endswith('Threshold XR/AppData/com.demo'))
        self.assertNotIn(str(folder), p['android']['userdata'])
        self.assertEqual(p['environment']['QXR_STEAM_APP_ID'], '7')

    def test_the_wrong_version_is_explained(self):
        manifest = self.root.parents[1] / 'appmanifest_7.acf'
        for flags, depot, message in ((4, '8', 'not installed the Android version'), (6, '9', 'still updating')):
            manifest.write_text('"AppState"\n{\n\t"StateFlags"\t\t"%d"\n\t"InstalledDepots"\n\t{\n\t\t"%s"\n\t\t{\n\t\t}\n\t}\n}\n' % (flags, depot))
            self.assertIn(message, android_steam.problems(self.game, self.root)[0])
        manifest.write_text(manifest.read_text().replace('"6"', '"4"'))
        self.assertEqual(android_steam.problems(self.game, self.root), [])
        self.apk.unlink()
        self.assertIn('demo.apk is missing', android_steam.problems(self.game, self.root)[0])


class SteamTool(unittest.TestCase):
    def call(self, folder, *arguments, runner=None, **env):
        shutil.copy2(TOOL, folder / 'run')
        if runner:
            (folder / 'runner').write_text(runner)
            (folder / 'runner').chmod(0o755)
            (folder / 'config.json').write_text(json.dumps({
                'runner': str(folder / 'runner'), 'arguments': ['--x', 'y'], 'apps': {'7': ['--mine'], '8': ['--other']}}))
        return subprocess.run([str(folder / 'run'), *arguments], capture_output=True, text=True, env={
            'PATH': '/usr/bin:/bin', 'HOME': str(folder), 'TXR_NO_DIALOG': '1', **env})

    def test_one_entry_for_each_platform(self):
        text = (TOOL.parent / 'compatibilitytool.vdf').read_text()
        self.assertEqual(re.findall(r'"display_name" "(.*?)"\s+"from_oslist" "(.*?)"\s+"to_oslist" "macos"', text),
                         [(si.TOOL, 'linux'), (android_steam.TOOL, 'android')])

    def test_other_verbs_and_missing_setup(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            self.assertEqual(self.call(d, 'getcompatpath', 'x').returncode, 0)
            r = self.call(d, 'waitforexitandrun', 'x', SteamAppId='7')
            self.assertEqual(r.returncode, 1)
            self.assertIn('Restart Steam', r.stderr)
            r = self.call(d, 'waitforexitandrun', 'x', SteamAppId='7', STEAM_COMPAT_INSTALL_PATH='/g')
            self.assertIn('not set up', r.stderr)

    def test_the_selected_stack_names_the_runner(self):
        steam = {'SteamAppId': '7', 'STEAM_COMPAT_INSTALL_PATH': '/g'}
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            runner = d / 'Stack One/bin/threshold-run'
            runner.parent.mkdir(parents=True)
            runner.write_text('#!/bin/sh\necho "$@" > "$HOME/ran"\nfor a in "$@"; do [ "$p" = --status-file ] && s="$a"; p="$a"; done\n'
                              'echo \'{"event":"started"}\' > "$s"\n')
            runner.chmod(0o755)
            stack = d / 'Library/Application Support/Threshold XR/selected-launch-stack.json'
            stack.parent.mkdir(parents=True)
            stack.write_text(json.dumps({'framework_runner': str(runner)}))
            r = self.call(d, 'waitforexitandrun', '/g/x.sh', **steam)
            self.assertIn('too old', r.stderr)
            self.assertFalse((d / 'ran').exists())
            (runner.parents[1] / 'steam-tool').mkdir()
            shutil.copy2(TOOL, runner.parents[1] / 'steam-tool/run')
            r = self.call(d, 'waitforexitandrun', '/g/x.sh', **steam)
            self.assertEqual((r.returncode, r.stderr), (0, ''))
            self.assertTrue((d / 'ran').read_text().startswith('--steam-app 7 --steam-install /g'))

    def test_starts_the_runner_and_reports_problems(self):
        steam = {'SteamAppId': '7', 'STEAM_COMPAT_INSTALL_PATH': '/Steam Library/Demo'}
        status = 'for a in "$@"; do [ "$p" = --status-file ] && s="$a"; p="$a"; echo "$a" >> "$HOME/args"; done\n'
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            r = self.call(d, 'waitforexitandrun', '/g/demo.sh', '-novid', **steam,
                          runner='#!/bin/sh\necho "$PATH" > "$HOME/path"\n' + status + 'echo \'{"event":"started"}\' > "$s"\n')
            self.assertEqual((r.returncode, r.stderr), (0, ''))
            args = (d / 'args').read_text().splitlines()
            self.assertEqual(args[:4], ['--steam-app', '7', '--steam-install', '/Steam Library/Demo'])
            self.assertEqual(args[-5:], ['--x', 'y', '--mine', '--', '-novid'])
            self.assertIn('/opt/homebrew/bin', (d / 'path').read_text())
            r = self.call(d, 'waitforexitandrun', '/g/demo.sh', **steam,
                          runner='#!/bin/sh\n' + status + 'echo \'{"event":"problems","problems":["no headset"]}\' > "$s"; exit 2\n')
            self.assertEqual(r.returncode, 2)
            self.assertIn('No headset.', r.stderr)


if __name__ == '__main__':
    unittest.main()
