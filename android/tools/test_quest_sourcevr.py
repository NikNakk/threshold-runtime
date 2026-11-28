# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
import hashlib
from pathlib import Path
import tempfile
import unittest
import zipfile

import quest_import


class SourceVRArchivePreparation(unittest.TestCase):
    def test_overlay_is_aliased_without_extracting_and_keeps_hash_verification(self):
        module = quest_import.source_preparer()
        data = b'packaged overlay'
        digest = hashlib.sha256(data).hexdigest()
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            path = root / 'app.apk'
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr('manifest', f'{digest} shaders/override.vpk\n')
                archive.writestr(f'assets/sourcevr/v1/blobs/sha256/{digest}', data)
            tree = root / 'app'
            destination = tree / 'data/sourcevr_runtime_data/v1/overlay/hl2'
            aliases = []
            with zipfile.ZipFile(path) as archive:
                self.assertEqual(module.stage_tree(archive, 'manifest', destination,
                                                   aliases=aliases, app_root=tree), 1)
            self.assertEqual(aliases, [('data/sourcevr_runtime_data/v1/overlay/hl2/shaders/override.vpk',
                                       f'assets/sourcevr/v1/blobs/sha256/{digest}')])
            self.assertFalse((destination / 'shaders/override.vpk').exists())

    def test_corrupt_blob_cannot_be_aliased(self):
        module = quest_import.source_preparer()
        digest = hashlib.sha256(b'expected').hexdigest()
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            path = root / 'app.apk'
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr('manifest', f'{digest} bad.vpk\n')
                archive.writestr(f'assets/sourcevr/v1/blobs/sha256/{digest}', b'corrupt')
            with zipfile.ZipFile(path) as archive, self.assertRaises(ValueError):
                module.stage_tree(archive, 'manifest', root / 'app/data',
                                  aliases=[], app_root=root / 'app')
