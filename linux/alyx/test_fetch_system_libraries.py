# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fetch_system_libraries as fetch


class Download(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)
        self.good, self.other, self.target = self.dir / 'good', self.dir / 'other', self.dir / 'target'
        self.good.write_bytes(b'pinned')
        self.other.write_bytes(b'something else')

    def download(self, url, archive):
        fetch.download({'url': url.as_uri(), 'archive': archive.as_uri(),
                        'sha256': hashlib.sha256(b'pinned').hexdigest()}, self.target)
        return self.target.read_bytes()

    def test_the_archive_is_used_when_debian_dropped_or_replaced_a_version(self):
        for url in (self.good, self.dir / 'missing', self.other):
            self.assertEqual(self.download(url, self.good), b'pinned')

    def test_anything_but_the_pinned_file_is_refused(self):
        for archive in (self.other, self.dir / 'missing'):
            with self.assertRaisesRegex(ValueError, 'could not download target'):
                self.download(self.dir / 'missing', archive)


if __name__ == '__main__':
    unittest.main()
