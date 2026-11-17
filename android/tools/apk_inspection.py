# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Read APK identity and engine evidence without executing or decoding guest code.

The binary XML reader handles string pools and start tags only. It deliberately does
not resolve Android resource references; resource labels are resolved during preparation.
"""
from pathlib import PurePosixPath
import struct
import xml.etree.ElementTree as ET
import zipfile

ANDROID = 'http://schemas.android.com/apk/res/android'
NONE = 0xffffffff
MAX_METADATA = 8 * 1024 * 1024


def manifest_elements(data):
    if data.lstrip().startswith(b'<'):
        return [(element.tag, {key.rsplit('}', 1)[-1]: value for key, value in element.attrib.items()})
                for element in ET.fromstring(data).iter()]
    if len(data) < 8 or struct.unpack_from('<H', data)[0] != 3:
        raise ValueError('AndroidManifest.xml is not Android binary XML.')
    strings, result = [], []
    end = struct.unpack_from('<I', data, 4)[0]
    if end > len(data):
        raise ValueError('Truncated Android manifest.')
    offset = struct.unpack_from('<H', data, 2)[0]

    def string(index):
        if index == NONE:
            return ''
        if index >= len(strings):
            raise ValueError('Invalid manifest string index.')
        return strings[index]

    while offset < end:
        kind, header, size = struct.unpack_from('<HHI', data, offset)
        if header < 8 or size < header or offset + size > end:
            raise ValueError('Invalid manifest chunk.')
        chunk = data[offset:offset + size]
        if kind == 1:
            if header < 28:
                raise ValueError('Invalid manifest string pool.')
            count, _, flags, start = struct.unpack_from('<IIII', chunk, 8)
            if header + count * 4 > len(chunk):
                raise ValueError('Invalid manifest string offsets.')
            strings = []
            for index in range(count):
                pos = start + struct.unpack_from('<I', chunk, header + index * 4)[0]
                if pos < start or pos >= len(chunk):
                    raise ValueError('Invalid manifest string offset.')
                if flags & 0x100:
                    def length8(pos):
                        value = chunk[pos]
                        return (((value & 0x7f) << 8) | chunk[pos + 1], pos + 2) if value & 0x80 else (value, pos + 1)
                    _, pos = length8(pos)  # UTF-16 character count
                    length, pos = length8(pos)
                    raw = chunk[pos:pos + length]
                    if len(raw) != length:
                        raise ValueError('Truncated manifest string.')
                    strings.append(raw.decode('utf-8'))
                else:
                    length = struct.unpack_from('<H', chunk, pos)[0]
                    pos += 2
                    if length & 0x8000:
                        length = ((length & 0x7fff) << 16) | struct.unpack_from('<H', chunk, pos)[0]
                        pos += 2
                    raw = chunk[pos:pos + length * 2]
                    if len(raw) != length * 2:
                        raise ValueError('Truncated manifest string.')
                    strings.append(raw.decode('utf-16le'))
        elif kind == 0x102:
            name = string(struct.unpack_from('<I', chunk, 20)[0])
            start, stride, count = struct.unpack_from('<HHH', chunk, 24)
            if stride < 20 or 16 + start + count * stride > len(chunk):
                raise ValueError('Invalid manifest attributes.')
            attributes = {}
            for index in range(count):
                pos = 16 + start + index * stride
                _, key, raw, _, _, value_type, value = struct.unpack_from('<IIIHBBI', chunk, pos)
                if raw != NONE:
                    value = string(raw)
                elif value_type == 3:
                    value = string(value)
                elif value_type == 0x12:
                    value = 'true' if value else 'false'
                elif value_type in (0x10, 0x11):
                    value = str(value)
                else:
                    value = f'@0x{value:08x}'
                attributes[string(key)] = value
            result.append((name, attributes))
        offset += size
    if not result or result[0][0] != 'manifest':
        raise ValueError('APK has no manifest root.')
    return result


def metadata(archive):
    def read(name):
        if archive.getinfo(name).file_size > MAX_METADATA:
            raise ValueError(f'APK metadata is too large: {name}')
        return archive.read(name)
    names = set(archive.namelist())
    for name in names:
        if PurePosixPath(name).is_absolute() or '..' in PurePosixPath(name).parts or '\\' in name:
            raise ValueError('APK contains an unsafe ZIP path.')
    elements = manifest_elements(read('AndroidManifest.xml'))
    manifest = next(attributes for tag, attributes in elements if tag == 'manifest')
    application = next((attributes for tag, attributes in elements if tag == 'application'), {})
    label = application.get('label', '')
    activities = [attributes.get('name', '') for tag, attributes in elements if tag == 'activity']
    config = {}
    boot = 'assets/bin/Data/boot.config'
    if boot in names:
        config = dict(line.strip().split('=', 1) for line in read(boot).decode('utf-8').splitlines() if '=' in line)
    xr_apis = []
    if config.get('xrsdk-pre-init-library') == 'UnityOpenXR' or any('openxr' in name.lower() for name in names):
        xr_apis.append('OpenXR')
    if any(name.endswith('/libvrapi.so') for name in names):
        xr_apis.append('Oculus Mobile VrApi')
    return dict(xr_apis=xr_apis, package=manifest.get('package', ''), version=manifest.get('versionName', ''),
                version_code=manifest.get('versionCode', ''),
                title=label if label and not label.startswith('@') else manifest.get('package', ''),
                activities=activities, abis=sorted({name.split('/')[1] for name in names if name.startswith('lib/') and name.endswith('.so')}),
                libraries=sorted(name for name in names if name.startswith('lib/') and name.endswith('.so')),
                meta_platform_sdk_present=any(name.endswith('/libovrplatformloader.so') for name in names),
                boot_config=config), names
