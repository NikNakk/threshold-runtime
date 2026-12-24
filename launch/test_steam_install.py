#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""Tests for running a guest from a Steam install, and for the Steam tool that starts it.

  python3 launch/test_steam_install.py
"""
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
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
import steam_install as si
import test_threshold_run as base

tr = base.tr
TOOL = HERE.parent / 'linux/alyx/steam-tool/run'
loader = importlib.machinery.SourceFileLoader('steam_tool', str(TOOL))
tool = importlib.util.module_from_spec(importlib.util.spec_from_loader('steam_tool', loader))
loader.exec_module(tool)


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


class SteamTool(unittest.TestCase):
    STEAM = ['/g/hlvr.sh', '-vr', '-steam', '-noasserts', '-nopassiveasserts', '+map', 'startup', '-vulkan']

    def test_only_the_players_own_options_are_kept(self):
        self.assertEqual(tool.player_arguments([*self.STEAM, 'MWXR_ALYX=native']), [])
        self.assertEqual(tool.player_arguments([*self.STEAM, 'A=1', '%command%', '-novid', '+map', 'a1_intro']),
                         ['-novid', '+map', 'a1_intro'])

    def call(self, folder, *arguments, runner=None, **env):
        shutil.copy2(TOOL, folder / 'run')
        if runner:
            (folder / 'runner').write_text(runner)
            (folder / 'runner').chmod(0o755)
            (folder / 'config.json').write_text(json.dumps({'runner': str(folder / 'runner'), 'arguments': ['--x', 'y']}))
        return subprocess.run([str(folder / 'run'), *arguments], capture_output=True, text=True, env={
            'PATH': '/usr/bin:/bin', 'HOME': str(folder), 'TXR_NO_DIALOG': '1', **env})

    def test_other_games_other_verbs_and_missing_setup(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            self.assertEqual(self.call(d, 'getcompatpath', 'x').returncode, 0)
            r = self.call(d, 'waitforexitandrun', 'x', SteamAppId='620')
            self.assertEqual(r.returncode, 1)
            self.assertIn('only runs Half-Life: Alyx', r.stderr)
            r = self.call(d, 'waitforexitandrun', 'x', SteamAppId='546560', STEAM_COMPAT_INSTALL_PATH='/g')
            self.assertIn('not set up', r.stderr)

    def test_starts_the_runner_and_reports_problems(self):
        steam = {'SteamAppId': '546560', 'STEAM_COMPAT_INSTALL_PATH': '/Steam Library/Alyx'}
        status = 'for a in "$@"; do [ "$p" = --status-file ] && s="$a"; p="$a"; echo "$a" >> "$HOME/args"; done\n'
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            r = self.call(d, 'waitforexitandrun', *self.STEAM, '-novid', **steam,
                          runner='#!/bin/sh\n' + status + 'echo \'{"event":"started"}\' > "$s"\n')
            self.assertEqual((r.returncode, r.stderr), (0, ''))
            args = (d / 'args').read_text().splitlines()
            self.assertEqual(args[:3], ['alyx', '--steam-install', '/Steam Library/Alyx'])
            self.assertEqual(args[-4:], ['--x', 'y', '--', '-novid'])
            r = self.call(d, 'waitforexitandrun', *self.STEAM, **steam,
                          runner='#!/bin/sh\n' + status + 'echo \'{"event":"problems","problems":["no headset"]}\' > "$s"; exit 2\n')
            self.assertEqual(r.returncode, 2)
            self.assertIn('No headset.', r.stderr)


if __name__ == '__main__':
    unittest.main()
