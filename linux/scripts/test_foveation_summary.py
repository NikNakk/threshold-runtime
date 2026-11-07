#!/usr/bin/env python3
# Copyright 2026, Nick Kennedy
# SPDX-License-Identifier: BSL-1.0
import unittest
from summarize_foveation_trace import summarize

class EvidenceTests(unittest.TestCase):
    def test_resolution_does_not_become_execution(self):
        result=summarize('  [vk] fdm resolve=vkCmdSetFragmentShadingRateKHR\n')
        self.assertEqual(result['function_lookups']['vkCmdSetFragmentShadingRateKHR'],1)
        self.assertEqual(result['shading_rate_command_calls'],0)
        self.assertIsNone(result['extensions']['VK_EXT_fragment_density_map']['driver_available'])

    def test_actual_calls_features_and_bypass_remain_distinct(self):
        result=summarize('''fdm-observe GetPhysicalDeviceFeatures2 called
fdm observe GetPhysicalDeviceFeatures2 result features map=0 dynamic=0 nonSubsampled=0
fdm-observe dispatch-bypass name=vkCreateImage native_target_changed
fdm strict-device-request extension=VK_EXT_fragment_density_map
fdm strict-device-forwarded extension=VK_EXT_fragment_density_map
strict vkCreateDevice driver result=-8
''','available_device_extension=VK_EXT_metal_objects version=1\n')
        self.assertEqual(result['observed_query_calls']['GetPhysicalDeviceFeatures2'],1)
        self.assertEqual(result['device_creation_results'],[-8])
        self.assertFalse(result['extensions']['VK_EXT_fragment_density_map']['driver_available'])
        self.assertTrue(result['extensions']['VK_EXT_fragment_density_map']['game_requested'])
        self.assertEqual(result['native_dispatch_bypasses'],['vkCreateImage'])

    def test_shader_and_gaze_are_evidence_without_acceleration_claim(self):
        result=summarize('''fdm-observe shader capability=5291
fdm-observe shader builtin=5292 target=1
OpenVR foveation trace: api=GetEyeTrackedFoveationCenter call=0 result=false output_unchanged=true
''')
        self.assertEqual(result['density_shader_metadata']['FragmentDensityEXT'],1)
        self.assertEqual(result['density_shader_metadata']['FragSizeEXT'],1)
        self.assertEqual(len(result['openvr_gate_records']),1)
        self.assertNotIn('accelerated',result)

if __name__=='__main__':unittest.main()
