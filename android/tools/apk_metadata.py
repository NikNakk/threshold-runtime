# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Write the two text files Klepton reads about an app: AndroidManifest.xml and apktool.yml.

They keep the names and shapes apktool gives them, so trees from either look the same to the
host. References to the app's own strings, numbers and booleans become their default values, as
Android would answer; other references keep their name (@mipmap/app_icon) or, when they belong to
Android itself, their number (@android:0x01030007).
"""
import json
from pathlib import Path
import re
import struct
from xml.sax.saxutils import escape
import xml.etree.ElementTree as ET
import zipfile

from apk_inspection import MAX_METADATA, NONE, manifest_elements, string_pool

MAX_RESOURCES = 64 * 1024 * 1024
SIMPLE = ('string', 'bool', 'integer')


def chunks(data, offset, end):
    """(kind, start, header size, size) of each chunk in a range."""
    while offset + 8 <= end:
        kind, header, size = struct.unpack_from('<HHI', data, offset)
        if header < 8 or size < header or offset + size > end:
            raise ValueError('Invalid Android resource chunk.')
        yield kind, offset, header, size
        offset += size


class Resources:
    """Names and default values from resources.arsc."""

    def __init__(self, data=None):
        self.names, self.values = {}, {}
        if not data:
            return
        kind, header, size = struct.unpack_from('<HHI', data)
        if kind != 2 or size > len(data):
            raise ValueError('resources.arsc is not an Android resource table.')
        strings = []
        for kind, at, inner, length in chunks(data, header, size):
            if kind == 1:
                strings = string_pool(data[at:at + length])
            elif kind == 0x200:
                self.package(data, at, inner, length, strings)

    def package(self, data, at, header, length, strings):
        number = struct.unpack_from('<I', data, at + 8)[0]
        types_at, _, keys_at = struct.unpack_from('<III', data, at + 268)
        pools = {start - at: data[start:start + size]
                 for kind, start, _, size in chunks(data, at + header, at + length) if kind == 1}
        types, keys = string_pool(pools[types_at]), string_pool(pools[keys_at])
        for kind, start, inner, size in chunks(data, at + header, at + length):
            if kind != 0x201:
                continue
            type_id, flags, _, count, entries = struct.unpack_from('<BBHII', data, start + 8)
            config_size = struct.unpack_from('<I', data, start + 20)[0]
            default = not any(data[start + 24:start + 20 + config_size])
            for index, entry in self.entries(data, start + inner, count, flags):
                if entry is None:
                    continue
                place = start + entries + entry
                entry_size, entry_flags, key = struct.unpack_from('<HHI', data, place)
                identity = number << 24 | type_id << 16 | index
                if entry_flags & 8:  # compact: the value's type is in the flags, its key in the size
                    key, value = entry_size, (entry_flags >> 8, struct.unpack_from('<I', data, place + 4)[0])
                elif entry_flags & 1:
                    value = None
                else:
                    value = struct.unpack_from('<xxxBI', data, place + entry_size)
                self.names[identity] = (types[type_id - 1], keys[key])
                if value and (default or identity not in self.values):
                    value_type, raw = value
                    self.values[identity] = (value_type, strings[raw] if value_type == 3 else raw)

    @staticmethod
    def entries(data, at, count, flags):
        """(entry index, offset or None) in each of the three ways the table can be stored."""
        for i in range(count):
            if flags & 1:  # sparse
                index, offset = struct.unpack_from('<HH', data, at + 4 * i)
                yield index, offset * 4
            elif flags & 2:  # 16-bit offsets
                offset = struct.unpack_from('<H', data, at + 2 * i)[0]
                yield i, None if offset == 0xffff else offset * 4
            else:
                offset = struct.unpack_from('<I', data, at + 4 * i)[0]
                yield i, None if offset == NONE else offset

    def text(self, value_type, value, depth=0):
        """A typed value as the manifest should show it."""
        if value_type == 3:
            return value
        if value_type == 0x12:
            return 'true' if value else 'false'
        if value_type == 0x10:
            return str(struct.unpack('<i', struct.pack('<I', value))[0])
        if value_type == 0x11:
            return str(value)
        if value_type == 4:
            return repr(struct.unpack('<f', struct.pack('<I', value))[0])
        if value_type in (1, 7):
            kind, name = self.names.get(value, (None, None))
            if kind in SIMPLE and value in self.values and depth < 8:
                return self.text(*self.values[value], depth + 1)
            return f'@{kind}/{name}' if kind else f'@android:0x{value:08x}' if value >> 24 == 1 else f'@0x{value:08x}'
        return f'0x{value:08x}'


def manifest_xml(data, resources):
    """The manifest as text, one element per line."""
    if data.lstrip().startswith(b'<'):
        return data.decode()
    manifest_elements(data)  # checks the whole file first
    strings, prefixes, lines, opened = [], {}, ['<?xml version="1.0" encoding="utf-8"?>'], []

    def string(index):
        return '' if index == NONE else strings[index]

    def close_tag():
        if opened and opened[-1][1]:
            lines[-1] += '>'
            opened[-1][1] = False

    header, end = struct.unpack_from('<HI', data, 2)
    for kind, at, _, size in chunks(data, header, end):
        if kind == 1:
            strings = string_pool(data[at:at + size])
        elif kind == 0x100:
            prefix, uri = struct.unpack_from('<II', data, at + 16)
            prefixes[uri] = string(prefix)
        elif kind == 0x102:
            close_tag()
            tag = string(struct.unpack_from('<I', data, at + 20)[0])
            start, stride, count = struct.unpack_from('<HHH', data, at + 24)
            attributes = [] if opened else [(f'xmlns:{p}', string(uri)) for uri, p in prefixes.items()]
            for index in range(count):
                space, key, raw, _, _, value_type, value = struct.unpack_from('<IIIHBBI', data, at + 16 + start + index * stride)
                shown = string(raw) if raw != NONE else string(value) if value_type == 3 else resources.text(value_type, value)
                attributes.append(((prefixes[space] + ':' if prefixes.get(space) else '') + string(key), shown))
            lines.append('    ' * len(opened) + f'<{tag}' + ''.join(
                f' {k}="{escape(v, {chr(34): "&quot;", chr(10): "&#10;", chr(9): "&#9;"})}"' for k, v in attributes if k))
            opened.append([tag, True])
        elif kind == 0x103:
            tag, empty = opened.pop()
            if empty:
                lines[-1] += '/>'
            else:
                lines.append('    ' * len(opened) + f'</{tag}>')
    return '\n'.join(lines) + '\n'


def scalar(value):
    return value if re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._+-]*', value) else json.dumps(value)


def write(archive, tree):
    """Write both files for an open APK into the folder `tree`."""
    def read(name, limit):
        if archive.getinfo(name).file_size > limit:
            raise ValueError(f'APK metadata is too large: {name}')
        return archive.read(name)
    try:
        table = read('resources.arsc', MAX_RESOURCES) if 'resources.arsc' in archive.namelist() else None
        text = manifest_xml(read('AndroidManifest.xml', MAX_METADATA), Resources(table))
        root = ET.fromstring(text.encode())
    except (IndexError, KeyError, struct.error, UnicodeDecodeError, ET.ParseError) as error:
        raise ValueError(f"the APK's description of itself could not be read ({error!r})") from error
    version = {key: value for key in ('versionCode', 'versionName')
               if (value := root.get('{http://schemas.android.com/apk/res/android}' + key))}
    tree = Path(tree)
    tree.mkdir(parents=True, exist_ok=True)
    (tree / 'AndroidManifest.xml').write_text(text)
    (tree / 'apktool.yml').write_text('versionInfo:\n' + ''.join(f'  {k}: {scalar(v)}\n' for k, v in version.items()))
