#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
"""Generate core 1.0 dispatch names from the official OpenXR registry."""
import sys
import xml.etree.ElementTree as ET

root = ET.parse(sys.argv[1]).getroot()
feature = next(f for f in root.findall('feature') if f.get('name') == 'XR_VERSION_1_0')
names = [c.get('name') for c in feature.findall('./require/command')]
assert len(names) == len(set(names)) and 'xrEndFrame' in names
print('// Generated from OpenXR xr.xml; do not edit.\nstatic const char *const qxr_core_names[] = {')
for name in names:
    print(f'    "{name}",')
print('};')
