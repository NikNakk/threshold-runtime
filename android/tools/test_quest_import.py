# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import apk_inspection
import quest_import as importer
import quest_pin


class QuestImportTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.apk = self.root / 'app with spaces.apk'
        self.output = self.root / 'prepared'

    def apk_file(self, engine='unity', package='com.example.game'):
        with zipfile.ZipFile(self.apk, 'w') as archive:
            archive.writestr('AndroidManifest.xml', f'''<manifest xmlns:android="http://schemas.android.com/apk/res/android"
                package="{package}" android:versionCode="42" android:versionName="1.2.3">
                <application android:label="Example"><activity android:name="android.app.NativeActivity"/></application></manifest>''')
            if engine == 'unity':
                for library in quest_pin.REQUIRED:
                    archive.writestr('lib/arm64-v8a/' + library, b'fixture')
                archive.writestr(quest_pin.BOOT, 'xrsdk-pre-init-library=UnityOpenXR\n')
            elif engine == 'sourcevr':
                archive.writestr('assets/sourcevr/v1/native/hl2.load', 'fixture')
            elif engine == 'unreal':
                archive.writestr('lib/arm64-v8a/libUnreal.so', b'fixture')
        return quest_pin.sha256(self.apk)

    def decode(self, command, **kwargs):
        tree = Path(command[command.index('-o') + 1])
        tree.mkdir(parents=True)
        with zipfile.ZipFile(command[-1]) as archive:
            archive.extractall(tree)
        (tree / 'apktool.yml').write_text('versionInfo:\n  versionCode: 42\n  versionName: 1.2.3\n')

    def test_inspection_is_independent_of_apktool(self):
        self.apk_file()
        with patch.object(importer.shutil, 'which', return_value=None):
            info = importer.inspect(self.apk)
        self.assertEqual(info['adapter'], 'unity-openxr')
        self.assertEqual(info['package'], 'com.example.game')
        self.assertEqual(info['version'], '1.2.3')
        self.assertTrue(info['supported'])
        self.assertEqual(info['abis'], ['arm64-v8a'])
        self.assertEqual(info['dependencies'], [{'name': 'apktool', 'available': False}])

    def test_unity_expansion_requires_a_matching_obb(self):
        self.apk_file()
        with zipfile.ZipFile(self.apk, 'a') as archive:
            archive.writestr(importer.OBB_GUID, 'fixture')
        info = importer.inspect(self.apk)
        self.assertFalse(info['supported'])
        self.assertIn('Matching OBB required', info['problems'][0])

        obb = self.root / info['obb']['name']
        with zipfile.ZipFile(obb, 'w') as archive:
            archive.writestr('unity_obb_guid', 'other-build')
        self.assertIn('does not match the APK', importer.inspect(self.apk)['problems'][0])

        with zipfile.ZipFile(obb, 'w') as archive:
            archive.writestr('unity_obb_guid', 'fixture')
        self.assertTrue(importer.inspect(self.apk)['supported'])
        with patch.object(importer.shutil, 'which', return_value='/apktool'), patch.object(quest_pin.subprocess, 'run', side_effect=self.decode):
            receipt = importer.prepare(self.apk, self.output, 'example', info['sha256'])
        managed = self.output / obb.name
        self.assertEqual(managed.read_bytes(), obb.read_bytes())
        self.assertEqual(receipt['obb']['sha256'], quest_pin.sha256(obb))
        profile = json.loads(Path(receipt['profile']).read_text())
        self.assertEqual(profile['android']['obb'], receipt['obb'])
        self.assertEqual(profile['android']['obb']['path'], str(managed))

    def test_unity_preparation_preserves_pin_and_writes_receipt_and_profile(self):
        digest = self.apk_file()
        with patch.object(importer.shutil, 'which', return_value='/apktool'), patch.object(quest_pin.subprocess, 'run', side_effect=self.decode):
            receipt = importer.prepare(self.apk, self.output, 'example', digest, components={'host': '/chosen/quest_host'})
        profile = json.loads(Path(receipt['profile']).read_text())
        pin = json.loads(Path(receipt['pin']).read_text())
        self.assertEqual(pin['sha256'], digest)
        self.assertEqual(pin['kind'], 'unity')
        self.assertEqual(profile['components']['host'], '/chosen/quest_host')
        self.assertNotIn('host', profile['shared_components'])
        self.assertIn('zink', profile['shared_components'])
        self.assertIn('monado_client_manifest', profile['shared_components'])
        self.assertEqual(profile['android']['apk'], str(self.output / 'application.apk'))
        self.assertEqual(profile['preparation']['adapter'], 'unity-openxr')
        self.assertEqual(profile['environment']['KL_GLFB'], '1')
        self.assertEqual(profile['environment']['KL_GLFB_BACKEND'], 'zink')
        self.assertEqual(profile['environment']['KL_ZINK_DIR'], '${component.zink}')
        self.assertIn('${component.zink}/src/mesa/glapi/es2api/libGLESv2.dylib', profile['android']['files'])
        self.assertFalse(receipt['headset_validated'])
        self.assertFalse(pin['headset_validated'])
        self.assertEqual(json.loads((self.output / 'preparation.json').read_text()), receipt)
        self.assertEqual((self.output / 'application.apk').read_bytes(), self.apk.read_bytes())

    def test_apk_assets_import_keeps_only_boot_and_libraries(self):
        self.apk_file()
        with zipfile.ZipFile(self.apk, 'a') as archive:
            archive.writestr('assets/bin/Data/data.unity3d', b'large content')
        digest = quest_pin.sha256(self.apk)
        with patch.object(importer.shutil, 'which', return_value='/apktool'), patch.object(quest_pin.subprocess, 'run', side_effect=self.decode):
            receipt = importer.prepare(self.apk, self.output, 'example', digest, apk_assets=True)
        tree = self.output / 'app'
        self.assertTrue((tree / quest_pin.BOOT).is_file())
        self.assertTrue((tree / 'lib/arm64-v8a/libmain.so').is_file())
        self.assertFalse((tree / 'assets/bin/Data/data.unity3d').exists())
        profile = json.loads(Path(receipt['profile']).read_text())
        self.assertEqual(profile['environment']['QXR_APK_ASSETS'], '1')
        self.assertEqual(receipt['storage']['assets'], 'apk')
        self.assertEqual(quest_pin.sha256(self.output / 'application.apk'), digest)

    def test_sourcevr_has_precedence_and_rejects_unrecognised_release(self):
        self.apk_file('sourcevr', 'com.sourcevrport.hl2vr')
        info = importer.inspect(self.apk)
        self.assertEqual(info['adapter'], 'sourcevr')
        self.assertFalse(info['supported'])
        self.assertIn('SHA-256', info['problems'][0])
        self.assertEqual(info['games'], [])

    def test_apk_libraries_import_has_no_extracted_shared_objects(self):
        digest = self.apk_file()
        with patch.object(importer.shutil, 'which', return_value='/apktool'), patch.object(quest_pin.subprocess, 'run', side_effect=self.decode):
            receipt = importer.prepare(self.apk, self.output, 'example', digest, apk_libraries=True)
        self.assertEqual(list((self.output / 'app').rglob('*.so')), [])
        self.assertTrue((self.output / 'app' / quest_pin.BOOT).exists())
        profile = json.loads(Path(receipt['profile']).read_text())
        self.assertEqual(profile['environment']['QXR_APK_ASSETS'], '1')
        self.assertEqual(profile['environment']['QXR_APK_LIBRARIES'], '1')
        self.assertNotIn('${android.app_root}/lib/arm64-v8a/libmain.so', profile['android']['files'])
        self.assertEqual(receipt['storage']['libraries'], 'apk')
        record = json.loads((self.output / 'app/quest-preparation.json').read_text())
        self.assertIn('libmain.so', record['libraries'])

    def source_pin(self):
        digest = self.apk_file('sourcevr', 'com.sourcevrport.hl2vr')
        pin = self.root / 'source-pin.json'
        pin.write_text(json.dumps({'sha256': digest, 'release': 'fixture', 'package': 'com.sourcevrport.hl2vr',
                                   'kind': 'native', 'target': 'sourcevr', 'headset_validated': False}))
        return pin, digest

    def test_sourcevr_validates_campaign_content_before_staging(self):
        pin, digest = self.source_pin()
        with patch.object(importer, 'SOURCE_PIN', pin), patch.object(importer.shutil, 'which', return_value='/apktool'):
            info = importer.inspect(self.apk)
            self.assertEqual([game['id'] for game in info['games']], list(importer.GAME_TITLES))
            self.assertEqual(info['abis'], ['arm64-v8a'])
            with self.assertRaisesRegex(ValueError, 'retail game folders'):
                importer.prepare(self.apk, self.output, 'source-test', digest, game='portal', content=self.root)
        self.assertFalse(self.output.exists())

    def test_sourcevr_profile_uses_native_door_and_zink(self):
        pin, digest = self.source_pin()
        content, portal = self.root / 'retail', self.root / 'portal-retail'
        for parent, name in [(content, 'hl2'), (content, 'platform'), (portal, 'portal')]:
            (parent / name).mkdir(parents=True)
        def stage(command, **kwargs):
            self.assertIn('--portal-content', command)
            tree = Path(command[command.index('--output') + 1])
            tree.mkdir()
            (tree / 'sourcevr-stage.json').write_text(json.dumps({'content_missing': [], 'private_gameinfo': True}))
        with patch.object(importer, 'SOURCE_PIN', pin), patch.object(importer.shutil, 'which', return_value='/apktool'), patch.object(importer.subprocess, 'run', side_effect=stage):
            receipt = importer.prepare(self.apk, self.output, 'source-test', digest, game='portal', content=content, portal_content=portal)
        profile = json.loads(Path(receipt['profile']).read_text())
        self.assertEqual(profile['title'], 'Portal (SourceVR)')
        self.assertEqual(profile['environment']['KL_GLFB_BACKEND'], 'zink')
        self.assertEqual(profile['environment']['KL_ZINK_DIR'], '${component.zink}')
        self.assertIn('${android.app_root}/quest-env', profile['android']['files'])
        self.assertEqual(json.loads(Path(receipt['pin']).read_text()), json.loads(pin.read_text()))

    def test_failed_decoder_rolls_back_without_touching_existing_output(self):
        digest = self.apk_file()
        with patch.object(importer.shutil, 'which', return_value='/apktool'), patch.object(quest_pin.subprocess, 'run', side_effect=RuntimeError('failed')):
            with self.assertRaisesRegex(RuntimeError, 'failed'):
                importer.prepare(self.apk, self.output, 'example', digest)
        self.assertFalse(self.output.exists())
        self.output.mkdir()
        (self.output / 'keep').write_text('original')
        with self.assertRaises(FileExistsError):
            importer.prepare(self.apk, self.output, 'example', digest)
        self.assertEqual((self.output / 'keep').read_text(), 'original')

    def test_sourcevr_apk_modes_forward_flags_and_keep_native_entry(self):
        pin, digest = self.source_pin()
        content = self.root / 'retail'
        for name in ('hl2', 'platform'):
            (content / name).mkdir(parents=True)
        def stage(command, **kwargs):
            self.assertIn('--apk-assets', command)
            self.assertIn('--apk-libraries', command)
            tree = Path(command[command.index('--output') + 1])
            tree.mkdir()
            (tree / 'sourcevr-stage.json').write_text(json.dumps({'content_missing': [], 'private_gameinfo': True}))
        with patch.object(importer, 'SOURCE_PIN', pin), patch.object(importer.shutil, 'which', return_value='/apktool'), patch.object(importer.subprocess, 'run', side_effect=stage):
            receipt = importer.prepare(self.apk, self.output, 'source-test', digest,
                                       game='hl2', content=content, apk_libraries=True)
        profile = json.loads(Path(receipt['profile']).read_text())
        self.assertEqual(profile['environment']['QXR_APK_ASSETS'], '1')
        self.assertEqual(profile['environment']['QXR_APK_LIBRARIES'], '1')
        self.assertNotIn('${android.app_root}/lib/arm64-v8a/liblauncher.so', profile['android']['files'])
        self.assertEqual(json.loads(Path(receipt['pin']).read_text())['kind'], 'native')

    def test_changed_apk_and_missing_dependency_cannot_publish(self):
        digest = self.apk_file()
        with self.assertRaisesRegex(ValueError, 'changed since inspection'):
            importer.prepare(self.apk, self.output, 'example', 'different')
        self.assertFalse(self.output.exists())
        with patch.object(importer.shutil, 'which', return_value=None):
            with self.assertRaisesRegex(ValueError, 'brew install apktool'):
                importer.prepare(self.apk, self.output, 'example', digest)
        self.assertFalse(self.output.exists())

    def test_unknown_engine_reports_evidence_without_claiming_support(self):
        self.apk_file('unreal')
        info = importer.inspect(self.apk)
        self.assertEqual(info['engine'], 'Unreal')
        self.assertIsNone(info['adapter'])
        self.assertFalse(info['supported'])
        self.assertIn('No preparation adapter', info['problems'][0])

    def test_unsafe_archive_cannot_be_inspected(self):
        self.apk_file()
        with zipfile.ZipFile(self.apk, 'a') as archive:
            archive.writestr('../escape', b'bad')
        with self.assertRaisesRegex(ValueError, 'unsafe ZIP path'):
            importer.inspect(self.apk)

    def binary_manifest(self, utf8):
        strings = ['manifest', 'package', 'com.example.binary', 'versionCode']
        encoded, offsets = b'', []
        for text in strings:
            offsets.append(len(encoded))
            value = text.encode('utf-8' if utf8 else 'utf-16le')
            encoded += (bytes([len(text), len(value)]) + value + b'\0') if utf8 else (struct.pack('<H', len(text)) + value + b'\0\0')
        start = 28 + 4 * len(strings)
        pool = struct.pack('<HHIIIIII', 1, 28, start + len(encoded), len(strings), 0, 0x100 if utf8 else 0, start, 0)
        pool += struct.pack('<' + 'I' * len(strings), *offsets) + encoded
        attribute = struct.pack('<IIIHBBI', 0xffffffff, 1, 2, 8, 0, 3, 2)
        attribute += struct.pack('<IIIHBBI', 0xffffffff, 3, 0xffffffff, 8, 0, 0x10, 42)
        node = struct.pack('<HHIII', 0x102, 16, 36 + len(attribute), 1, 0xffffffff)
        node += struct.pack('<IIHHHHHH', 0xffffffff, 0, 20, 20, 2, 0, 0, 0) + attribute
        return struct.pack('<HHI', 3, 8, 8 + len(pool) + len(node)) + pool + node

    def test_binary_manifest_utf8_utf16_and_typed_values(self):
        for utf8 in (True, False):
            result = apk_inspection.manifest_elements(self.binary_manifest(utf8))
            self.assertEqual(result, [('manifest', {'package': 'com.example.binary', 'versionCode': '42'})])

    def test_malformed_manifest_fails_instead_of_hanging(self):
        data = bytearray(self.binary_manifest(True))
        struct.pack_into('<I', data, 12, 0)
        with self.assertRaises(ValueError):
            apk_inspection.manifest_elements(bytes(data))


if __name__ == '__main__':
    unittest.main()
