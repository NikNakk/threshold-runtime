# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
from pathlib import Path
import subprocess
import struct
import random
import os
import sys
import tempfile
import unittest
import zipfile


@unittest.skipUnless(sys.platform == 'darwin', 'Native host fixture uses Darwin IO')
class APKAssetsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='quest-apk-assets-test-')
        cls.addClassCleanup(cls.temp.cleanup)
        cls.root = Path(cls.temp.name)
        android = Path(__file__).resolve().parents[1]
        cls.binary = cls.root / 'asset-test'
        subprocess.run(['clang', '-Wall', '-Wextra', '-Werror', '-g', '-fsanitize=address,undefined',
                        '-I', str(android), str(android / 'tests/apk_assets_test.c'),
                        str(android / 'apk_assets.c'), '-lz', '-o', str(cls.binary)], check=True)

    def archive(self, name, *, invalid=False):
        path = self.root / name
        with zipfile.ZipFile(path, 'w') as archive:
            archive.writestr('assets/dir/stored', b'0123456789')
            archive.writestr('assets/deflated', bytes(range(256)) * 1025,
                             compress_type=zipfile.ZIP_DEFLATED)
            archive.writestr('assets/empty', b'')
            archive.writestr('assets/empty-deflated', b'', compress_type=zipfile.ZIP_DEFLATED)
            archive.writestr('assets/emptydir/', b'')
            archive.writestr('assets/chunk-boundary', random.Random(42).randbytes(262144),
                             compress_type=zipfile.ZIP_DEFLATED)
            archive.writestr('assets/full-output-boundary', b'z' * 262144,
                             compress_type=zipfile.ZIP_DEFLATED)
            archive.writestr('lib/arm64-v8a/libfixture.so', b'\x7fELF' + b'library payload' * 4096,
                             compress_type=zipfile.ZIP_DEFLATED)
            if invalid:
                archive.writestr('assets/../escape', b'not allowed')
        return path

    def test_native_asset_access_and_mapping(self):
        subprocess.run([str(self.binary), str(self.archive('valid.apk')), 'good'], check=True)

    def test_unsafe_entry_refuses_the_mount(self):
        subprocess.run([str(self.binary), str(self.archive('unsafe.apk', invalid=True)), 'bad'], check=True)

    def test_truncated_archive_refuses_the_mount(self):
        path = self.archive('truncated.apk')
        path.write_bytes(path.read_bytes()[:-30])
        subprocess.run([str(self.binary), str(path), 'bad'], check=True)

    def test_sourcevr_content_and_library_aliases(self):
        path = self.archive('aliased.apk')
        aliases = self.root / 'aliases.tsv'
        aliases.write_text('threshold-runtime/apk-aliases-1\n'
                           'data/sourcevr_runtime_data/v1/overlay/hl2/test.vpk\tassets/deflated\n'
                           'lib/arm64-v8a/libalias.so\tlib/arm64-v8a/libfixture.so\n')
        subprocess.run([str(self.binary), str(path), 'aliases'], check=True,
                       env={**os.environ, 'QXR_APK_ALIASES': str(aliases)})

    def test_alias_cannot_replace_writable_sourcevr_data(self):
        path = self.archive('bad-alias.apk')
        aliases = self.root / 'unsafe-aliases.tsv'
        aliases.write_text('threshold-runtime/apk-aliases-1\n'
                           'SourceVRPort/user/hl2/save/progress.sav\tassets/deflated\n')
        subprocess.run([str(self.binary), str(path), 'bad'], check=True,
                       env={**os.environ, 'QXR_APK_ALIASES': str(aliases)})

    def test_bad_compressed_crc_is_not_served(self):
        path = self.archive('crc.apk')
        data = bytearray(path.read_bytes())
        start = data.index(b'PK\x01\x02')
        while start < len(data) and data[start:start+4] == b'PK\x01\x02':
            name_length, extra_length, comment_length = struct.unpack_from('<HHH', data, start + 28)
            name = data[start+46:start+46+name_length]
            if name == b'assets/deflated':
                crc, = struct.unpack_from('<I', data, start + 16)
                struct.pack_into('<I', data, start + 16, crc ^ 1)
                break
            start += 46 + name_length + extra_length + comment_length
        else:
            self.fail('fixture entry not found')
        path.write_bytes(data)
        subprocess.run([str(self.binary), str(path), 'corrupt'], check=True)
