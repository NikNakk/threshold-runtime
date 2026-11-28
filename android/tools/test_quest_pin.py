# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import quest_pin as pin


class QuestPinTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.apk = self.root / 'example.apk'
        with zipfile.ZipFile(self.apk, 'w') as archive:
            for library in pin.REQUIRED:
                archive.writestr('lib/arm64-v8a/' + library, b'fixture')
            archive.writestr(pin.BOOT, 'xrsdk-pre-init-library=UnityOpenXR\nxr-meta-enabled=1\n')
        self.output = self.root / 'pins' / 'example.json'
        self.tree = self.root / 'apps' / 'example'

    def decode(self, command, **kwargs):
        tree = Path(command[command.index('-o') + 1])
        tree.mkdir(parents=True)
        with zipfile.ZipFile(command[-1]) as archive:
            archive.extractall(tree)
        (tree / 'AndroidManifest.xml').write_text('''<manifest
            xmlns:android="http://schemas.android.com/apk/res/android" package="com.example.game">
            <application android:label="Example Game"/></manifest>''')
        (tree / 'apktool.yml').write_text('versionInfo:\n  versionCode: 42\n  versionName: 1.2.3\nresourcesInfo:\n  packageId: 127\n')

    def test_creates_pin_preparation_and_dry_run_command(self):
        with patch.object(pin.subprocess, 'run', side_effect=self.decode) as run:
            result = pin.create(self.apk, self.output, self.tree)
        self.assertEqual(run.call_count, 1)
        data = json.loads(self.output.read_text())
        self.assertEqual(data['sha256'], hashlib.sha256(self.apk.read_bytes()).hexdigest())
        self.assertEqual(data['bytes'], self.apk.stat().st_size)
        self.assertEqual(data['package'], 'com.example.game')
        self.assertEqual(data['release'], '1.2.3')
        self.assertEqual(data['version_code'], 42)
        self.assertEqual(data['app'], 'Example Game')
        self.assertFalse(data['headset_validated'])
        self.assertEqual(data['configured_renderer'], 'unverified')
        record = json.loads((self.tree / 'quest-preparation.json').read_text())
        self.assertEqual(record['pin'], str(self.output.resolve()))
        self.assertIn('libmain.so', record['libraries'])
        self.assertIn('--dry-run', result['dry_run_command'])
        self.assertIn('--apk', result['dry_run_command'])
        self.assertEqual(list(self.tree.parent.glob('.quest-pin-*')), [])

    def test_pin_only_prints_preparation_command_and_cleans_decode(self):
        with patch.object(pin.subprocess, 'run', side_effect=self.decode):
            result = pin.create(self.apk, self.output)
        self.assertIsNone(result['app_root'])
        self.assertIn('prepare-openbrush.py', result['prepare_command'])
        self.assertEqual(list(self.output.parent.glob('.quest-pin-*')), [])

    def test_stages_assets_and_arm64_without_dex_or_other_abis(self):
        with zipfile.ZipFile(self.apk, 'a') as archive:
            archive.writestr('AndroidManifest.xml', '<manifest/>')
            archive.writestr('assets/streaming/data.bin', b'needed asset')
            archive.writestr('lib/armeabi-v7a/libunity.so', b'wrong ABI')
            archive.writestr('classes.dex', b'unused bytecode')
        with patch.object(pin.subprocess, 'run', side_effect=self.decode):
            pin.create(self.apk, self.output, self.tree)
        self.assertEqual((self.tree / 'assets/streaming/data.bin').read_bytes(), b'needed asset')
        self.assertEqual((self.tree / 'lib/arm64-v8a/libunity.so').read_bytes(), b'fixture')
        self.assertFalse((self.tree / 'lib/armeabi-v7a').exists())
        self.assertFalse((self.tree / 'classes.dex').exists())

    def test_pin_cannot_be_written_inside_app_tree(self):
        with self.assertRaisesRegex(ValueError, 'outside'):
            pin.create(self.apk, self.tree / 'pin.json', self.tree)
        self.assertFalse(self.tree.exists())

    def test_existing_outputs_are_not_overwritten(self):
        self.output.parent.mkdir()
        self.output.write_text('original')
        with self.assertRaisesRegex(ValueError, 'new paths'):
            pin.create(self.apk, self.output)
        self.assertEqual(self.output.read_text(), 'original')

    def test_unsupported_apk_produces_no_pin(self):
        with zipfile.ZipFile(self.apk, 'w') as archive:
            archive.writestr('AndroidManifest.xml', 'fixture')
        with self.assertRaisesRegex(ValueError, 'ARM64 Unity OpenXR'):
            pin.create(self.apk, self.output)
        self.assertFalse(self.output.exists())

    def test_unsafe_archive_path_refused_before_decoding(self):
        with zipfile.ZipFile(self.apk, 'a') as archive:
            archive.writestr('../outside', b'fixture')
        with self.assertRaisesRegex(ValueError, 'unsafe ZIP path'):
            pin.create(self.apk, self.output)

    def test_target_and_release_cannot_escape_default_paths(self):
        for kwargs in ({'target': '../bad'}, {'release': '../bad'}, {'target': 'openbrush'}):
            with self.subTest(kwargs=kwargs), patch.object(pin.subprocess, 'run', side_effect=self.decode):
                with self.assertRaises(ValueError):
                    pin.create(self.apk, self.output, **kwargs)
            self.assertFalse(self.output.exists())

    def test_apktool_quoted_version_scalars(self):
        self.assertEqual(pin.scalar("'1.2.3'"), '1.2.3')
        self.assertEqual(pin.scalar('"1.2.3"'), '1.2.3')
        self.assertEqual(pin.scalar('42'), '42')


if __name__ == '__main__':
    unittest.main()
