# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

import quest_storage as storage


class ManagedCopyTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / 'source.apk'
        self.destination = self.root / 'managed.apk'
        self.source.write_bytes(b'original bytes')

    def test_copy_fallback_is_independent_and_refuses_overwrite(self):
        with patch.object(storage, '_clone', return_value=False):
            self.assertEqual(storage.copy_managed(self.source, self.destination), 'copy')
        self.source.write_bytes(b'changed')
        self.assertEqual(self.destination.read_bytes(), b'original bytes')
        with self.assertRaises(FileExistsError):
            storage.copy_managed(self.source, self.destination)

    def test_broken_destination_symlink_is_not_followed(self):
        target = self.root / 'absent'
        self.destination.symlink_to(target)
        with self.assertRaises(FileExistsError):
            storage.copy_managed(self.source, self.destination)
        self.assertFalse(target.exists())

    @unittest.skipUnless(sys.platform == 'darwin', 'APFS cloning requires macOS')
    def test_real_clone_remains_independent_after_writes_and_source_deletion(self):
        if not storage._clone(self.source, self.destination):
            self.skipTest('Temporary filesystem does not support cloning')
        self.assertNotEqual(self.source.stat().st_ino, self.destination.stat().st_ino)
        self.source.write_bytes(b'changed')
        self.assertEqual(self.destination.read_bytes(), b'original bytes')
        self.destination.write_bytes(b'local edit')
        self.assertEqual(self.source.read_bytes(), b'changed')
        self.source.unlink()
        self.assertEqual(self.destination.read_bytes(), b'local edit')
