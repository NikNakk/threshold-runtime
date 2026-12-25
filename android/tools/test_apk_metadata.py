# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
import io
from pathlib import Path
import struct
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile

import apk_metadata

ANDROID = 'http://schemas.android.com/apk/res/android'
NONE = 0xffffffff


def pool(strings):
    encoded, offsets = b'', []
    for text in strings:
        offsets.append(len(encoded))
        encoded += bytes([len(text), len(text.encode())]) + text.encode() + b'\0'
    encoded += bytes(-len(encoded) % 4)
    start = 28 + 4 * len(strings)
    return struct.pack('<HHIIIIII', 1, 28, start + len(encoded), len(strings), 0, 0x100, start, 0) + struct.pack(
        f'<{len(strings)}I', *offsets) + encoded


def table(entries, language=b'\0\0', type_id=1, flags=0):
    """One type chunk: entries are (key, value type, value) or None."""
    offsets, body = [], b''
    for entry in entries:
        offsets.append(NONE if entry is None else len(body))
        if entry:
            body += struct.pack('<HHI', 8, 0, entry[0]) + struct.pack('<HBBI', 8, 0, entry[1], entry[2])
    if flags == 1:
        index = b''.join(struct.pack('<HH', i, o // 4) for i, o in enumerate(offsets) if o != NONE)
        count = len(index) // 4
    else:
        index, count = struct.pack(f'<{len(offsets)}I', *offsets), len(offsets)
    config = struct.pack('<IHH2s2s', 28, 0, 0, language, b'\0\0') + bytes(16)
    header = 20 + len(config)
    start = header + len(index)
    return struct.pack('<HHIBBHII', 0x201, header, start + len(body), type_id, flags, 0, count, start) + config + index + body


def resources(*types):
    names, keys = pool(['string', 'mipmap', 'bool']), pool(['app_name', 'icon', 'other', 'flag'])
    body = names + keys + b''.join(types)
    package = struct.pack('<HHII', 0x200, 288, 288 + len(body), 0x7f) + bytes(256) + struct.pack(
        '<5I', 288, 0, 288 + len(names), 0, 0) + body
    strings = pool(['Demo & "Co"', 'Vorführung', 'icon.png'])
    return struct.pack('<HHII', 2, 12, 12 + len(strings) + len(package), 1) + strings + package


def manifest(*elements):
    """A binary manifest: elements are (name, attributes, children), an attribute (name, type, value)."""
    strings = ['android', ANDROID]

    def index(text):
        if text not in strings:
            strings.append(text)
        return strings.index(text)

    def element(name, attributes, children=()):
        packed = b''
        for key, kind, value in attributes:
            raw = index(value) if kind == 3 else NONE
            packed += struct.pack('<IIIHBBI', NONE if key == 'package' else 1, index(key), raw, 8, 0, kind,
                                  raw if kind == 3 else value)
        return (struct.pack('<HHIII', 0x102, 16, 36 + len(packed), 1, NONE)
                + struct.pack('<IIHHHHHH', NONE, index(name), 20, 20, len(attributes), 0, 0, 0) + packed
                + b''.join(element(*c) for c in children)
                + struct.pack('<HHIIIII', 0x103, 16, 24, 1, NONE, NONE, index(name)))
    body = b''.join(element(*e) for e in elements)
    body = struct.pack('<HHIIIII', 0x100, 16, 24, 1, NONE, 0, 1) + body
    strings_chunk = pool(strings)
    return struct.pack('<HHI', 3, 8, 8 + len(strings_chunk) + len(body)) + strings_chunk + body


class ApkMetadataTests(unittest.TestCase):
    def write(self, manifest_data, table_data=None):
        data = io.BytesIO()
        with zipfile.ZipFile(data, 'w') as archive:
            archive.writestr('AndroidManifest.xml', manifest_data)
            if table_data:
                archive.writestr('resources.arsc', table_data)
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        with zipfile.ZipFile(data) as archive:
            apk_metadata.write(archive, folder.name)
        return [(Path(folder.name) / n).read_text() for n in ('AndroidManifest.xml', 'apktool.yml')]

    def example(self, name='1.2.3'):
        return manifest(('manifest', [('versionCode', 0x10, 42), ('versionName', 3, name), ('package', 3, 'com.demo')], [
            ('uses-permission', [('name', 3, 'android.permission.INTERNET')]),
            ('application', [('label', 1, 0x7f010000), ('icon', 1, 0x7f020000), ('theme', 1, 0x01030007)], [
                ('meta-data', [('name', 3, 'on'), ('value', 1, 0x7f030000)]),
                ('meta-data', [('name', 3, 'level'), ('value', 0x10, 0xffffffff)]),
                ('meta-data', [('name', 3, 'unknown'), ('value', 1, 0x7f7f0000)])])]))

    def table(self, flags=0):
        return resources(table([(0, 3, 1)], b'de', flags=flags), table([(0, 3, 0)], flags=flags),
                         table([(1, 3, 2)], type_id=2, flags=flags), table([(3, 0x12, 1)], type_id=3, flags=flags))

    def test_references_become_what_android_would_answer(self):
        for flags in (0, 1):
            text, version = self.write(self.example(), self.table(flags))
            root = ET.fromstring(text.encode())
            application = root.find('application')
            self.assertEqual(root.get('package'), 'com.demo')
            self.assertEqual(application.get(f'{{{ANDROID}}}label'), 'Demo & "Co"')  # not the German one
            self.assertEqual(application.get(f'{{{ANDROID}}}icon'), '@mipmap/icon')
            self.assertEqual(application.get(f'{{{ANDROID}}}theme'), '@android:0x01030007')
            # Klepton reads these two lines as text, so their exact shape matters.
            self.assertIn('<uses-permission android:name="android.permission.INTERNET"/>', text)
            self.assertIn('<meta-data android:name="on" android:value="true"/>', text)
            self.assertIn('<meta-data android:name="level" android:value="-1"/>', text)
            self.assertIn('<meta-data android:name="unknown" android:value="@0x7f7f0000"/>', text)
            self.assertEqual(version, 'versionInfo:\n  versionCode: 42\n  versionName: 1.2.3\n')

    def test_works_without_a_resource_table_and_quotes_odd_versions(self):
        text, version = self.write(self.example('v 1 # beta'))
        self.assertIn('android:label="@0x7f010000"', text)
        self.assertIn('versionName: "v 1 # beta"', version)

    def test_damaged_files_are_refused(self):
        good = self.table()
        for data in (good[:200], b'\0' * 64, good[:12] + b'\xff' * 40 + good[52:]):
            with self.assertRaises(ValueError):
                self.write(self.example(), data)
        with self.assertRaises(ValueError):
            self.write(self.example()[:120])


if __name__ == '__main__':
    unittest.main()
