#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
"""Generate direct-import trampolines for OpenXR 1.0 core commands.

Some guests (SourceVR's libvrxr) link core xr* functions directly from
libopenxr_loader.so instead of resolving them through xrGetInstanceProcAddr.
Each trampoline resolves its command through qxr_get_proc for the guest's live
instance, so instance-gated behaviour (the GLES adapter, space tracing) is the
same as for a GIPA caller. Loader-level commands are served by qxr_lookup.
"""
import sys
import xml.etree.ElementTree as ET

LOADER = {'xrGetInstanceProcAddr', 'xrCreateInstance', 'xrEnumerateInstanceExtensionProperties',
          'xrEnumerateApiLayerProperties'}

root = ET.parse(sys.argv[1]).getroot()
feature = next(f for f in root.findall('feature') if f.get('name') == 'XR_VERSION_1_0')
core = [c.get('name') for c in feature.findall('./require/command')]
commands = {}
for command in root.findall('./commands/command'):
    proto = command.find('proto')
    if proto is None:
        continue
    commands[proto.find('name').text] = command

out = ['// Generated from OpenXR xr.xml by core_trampolines.py; do not edit.']
table = []
for name in core:
    if name in LOADER:
        continue
    command = commands[name]
    result = command.find('proto/type').text
    assert result == 'XrResult', name
    params, args = [], []
    for param in command.findall('param'):
        text = ''.join(t for node in [param] for t in node.itertext()).strip()
        params.append(' '.join(text.split()))
        args.append(param.find('name').text)
    out.append(f'static XrResult XRAPI_CALL qxr_direct_{name}({", ".join(params)}) {{')
    out.append(f'    static PFN_xrVoidFunction cache; static unsigned generation;')
    out.append(f'    PFN_{name} fn = (PFN_{name})qxr_direct_resolve("{name}", &cache, &generation);')
    out.append(f'    return fn ? fn({", ".join(args)}) : XR_ERROR_FUNCTION_UNSUPPORTED;')
    out.append('}')
    table.append(name)
out.append('static const struct { const char *name; PFN_xrVoidFunction fn; } qxr_direct_table[] = {')
out += [f'    {{"{n}", (PFN_xrVoidFunction)qxr_direct_{n}}},' for n in table]
out.append('};')
print('\n'.join(out))
