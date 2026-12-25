# SPDX-License-Identifier: MIT
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import zipfile
from stage_native import ROOT, stage


class NativeStageTests(unittest.TestCase):
    def test_staged_runtime_is_self_contained_and_has_no_user_data(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            host = root / 'host'
            host.write_text('#!/bin/sh\nexit 0\n')
            host.chmod(0o755)
            prefix = root / 'release'
            (prefix / 'licenses').mkdir(parents=True)
            shutil.copy2(ROOT / 'LICENSE', prefix / 'licenses')  # as the release script does
            stage(prefix, host, host)
            result = subprocess.run([str(prefix / 'bin/threshold-run'), '--help'], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            apk = root / 'app.apk'
            with zipfile.ZipFile(apk, 'w') as archive:
                archive.writestr('AndroidManifest.xml', '<manifest package="example.test"/>')
                archive.writestr('lib/arm64-v8a/libunity.so', b'\x7fELF')
            result = subprocess.run(['python3', str(prefix / 'android/tools/quest_import.py'), '--inspect', '--apk', str(apk)],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('sha256', json.loads(result.stdout))
            self.assertFalse(list(prefix.rglob('__pycache__')))
            self.assertFalse((prefix / 'profiles').exists())
            self.assertEqual(json.loads((prefix / 'linux/alyx/profile.json').read_text())['id'], 'alyx')
            self.assertTrue((prefix / 'steam-tool/run').stat().st_mode & 0o100)
            self.assertFalse(list(prefix.rglob('*.apk')))
            for name, words in {'LICENSE': 'Nick Kennedy', 'VeRantyx-LICENSE': 'Ag3497120', 'OpenVR-LICENSE': 'Valve',
                                'ALVR-hand_skeleton.inc': 'alvr-org'}.items():
                self.assertIn(words, (prefix / 'licenses' / name).read_text())
            self.assertTrue((prefix / 'bin/quest_host').is_file())
            self.assertTrue((prefix / 'bin/alyx_host').is_file())

    def test_staging_refuses_to_overwrite_existing_tools(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            host = root / 'host'
            host.write_text('host')
            host.chmod(0o755)
            stage(root / 'release', host, host)
            with self.assertRaises(FileExistsError):
                stage(root / 'release', host, host)


if __name__ == '__main__':
    unittest.main()
