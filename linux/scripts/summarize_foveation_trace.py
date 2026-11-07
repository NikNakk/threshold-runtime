#!/usr/bin/env python3
# Copyright 2026, Nick Kennedy
# SPDX-License-Identifier: BSL-1.0
"""Separate observed Vulkan/OpenVR calls from function resolution and static code."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re

EXTENSIONS = ['VK_EXT_fragment_density_map', 'VK_EXT_fragment_density_map2',
              'VK_EXT_fragment_density_map_offset', 'VK_QCOM_fragment_density_map_offset',
              'VK_KHR_fragment_shading_rate']


def summarize(log, driver_log=''):
    available=set(re.findall(r'^available_device_extension=(\S+)',driver_log,re.M))
    requested=set(re.findall(r'strict-device-request extension=(\S+)',log))
    forwarded=set(re.findall(r'strict-device-forwarded extension=(\S+)',log))
    create_results=[int(x) for x in re.findall(r'strict vkCreateDevice driver result=(-?\d+)',log)]
    shader_caps=Counter(int(x) for x in re.findall(r'fdm-observe shader capability=(\d+)',log))
    shader_builtins=Counter(int(x) for x in re.findall(r'fdm-observe shader builtin=(\d+)',log))
    openvr=[line[line.index('OpenVR foveation trace:'):] for line in log.splitlines() if 'OpenVR foveation trace:' in line]
    metadata=[line.strip() for line in log.splitlines() if re.search(
        r'fdm observe .* (?:features map=|offset-feature|offset-granularity|offset-count|offset-eye|attachment=|view=)',line)]
    return {
        'extensions': {e: {'driver_available':e in available if driver_log else None,
                           'game_requested':e in requested,'forwarded':e in forwarded} for e in EXTENSIONS},
        'device_creation_results':create_results,
        'function_lookups':dict(Counter(re.findall(r'fdm resolve=(\w*(?:FragmentDensity|FragmentShading|Subpass|RenderPass)\w*)',log))),
        'observed_query_calls':dict(Counter(re.findall(r'fdm-observe (GetPhysicalDevice\w+) called',log))),
        'extension_enumeration_calls':log.count('fdm-observe EnumerateDeviceExtensionProperties result='),
        'shading_rate_command_calls':log.count('fdm-observe CmdSetFragmentShadingRateKHR size='),
        'shader_capabilities':dict(shader_caps),'shader_builtins':dict(shader_builtins),
        'density_shader_metadata':{'FragmentDensityEXT':shader_caps[5291],
                                   'FragSizeEXT':shader_builtins[5292],'FragInvocationCountEXT':shader_builtins[5293]},
        'fdm_payload_records':metadata,'openvr_gate_records':openvr,
        'native_dispatch_bypasses':re.findall(r'fdm-observe dispatch-bypass name=(\S+)',log),
        'limitations': ['Function lookup does not establish execution or feature enablement.',
                       'Selected observational trampolines are not a complete Vulkan capture; dispatch bypasses leave gaps.',
                       'Reported extension availability comes from the separate selected-driver census.',
                       'No active foveation or acceleration is inferred from these records alone.']}


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log',type=Path)
    parser.add_argument('--driver-log',type=Path)
    args=parser.parse_args()
    print(json.dumps(summarize(args.log.read_text(errors='replace'),
                               args.driver_log.read_text(errors='replace') if args.driver_log else ''),indent=2))
