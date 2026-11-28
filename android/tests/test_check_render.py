# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Negative evidence controls for the compositor pixel/reuse acceptance gate."""
import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_render import verify


class RenderEvidenceTests(unittest.TestCase):
    def setUp(self):
        self.manifest = dict(layout='array', mode='android', headset=False)
        self.summary = dict(client_exit=0, simulated_hmd=True, target='debug_image')
        self.client = 'runtime=Monado\nno queue-idle wait\nquest-render: chain=0 images=3 layers=2\n'
        self.client += '\n'.join(f'quest-render: frame={i} phase={i // 20} time={1000 + i * 10} period=10 image0={i % 3} image1={i % 3}' for i in range(80))
        self.client += '\nquest-render: reuse chain=0 used=3 repeated=3\nquest-render: PASS\n'
        self.service = 'Simulated HMD\nDebug image target used\n'
        colors = [('255,0,0,255', '0,0,255,255'), ('0,255,0,255', '255,0,0,255'),
                  ('0,0,255,255', '0,255,0,255'), ('255,0,0,255', '0,0,255,255')]
        self.service += '\n'.join(f'vk-target frame={i} layer=0 rgbaL=({left}) rgbaC=(0,0,0,255) rgbaR=({right})'
                                  for i, (left, right) in enumerate(pair for pair in colors for _ in range(3)))

    def check(self):
        return verify(self.manifest, self.summary, self.client, self.service)

    def test_valid(self):
        self.assertTrue(self.check()['pass'])

    def test_wrong_or_stale_eye(self):
        self.service = self.service.replace('rgbaR=(0,0,255,255)', 'rgbaR=(255,0,0,255)', 1)
        with self.assertRaisesRegex(ValueError, 'wrong stereo pixels'):
            self.check()

    def test_no_gpu_evidence(self):
        self.service = 'Simulated HMD\nDebug image target used'
        with self.assertRaisesRegex(ValueError, 'no compositor GPU'):
            self.check()

    def test_missing_reuse_phase(self):
        self.service = '\n'.join(self.service.splitlines()[:-3])
        with self.assertRaisesRegex(ValueError, 'wrong compositor color/reuse sequence'):
            self.check()

    def test_bad_timing(self):
        self.client = self.client.replace('time=1010', 'time=1000')
        with self.assertRaisesRegex(ValueError, 'non-increasing'):
            self.check()

    def test_wrong_reuse_claim(self):
        self.client = self.client.replace('repeated=3', 'repeated=2')
        with self.assertRaisesRegex(ValueError, 'incorrect reuse'):
            self.check()

    def gles(self):
        self.manifest['graphics'] = 'gles'
        self.client = self.client.replace('no queue-idle wait\n', (
            "gles-metal: session uses XR_KHR_metal_enable on ANGLE's MTLDevice\n"
            'gles-metal: array swapchain: guest GL_TEXTURE_2D_ARRAY, one GPU layer copy per release\n'
            'gles-metal: release ordered by a Metal shared event on the application queue; no glFinish\n'))
        self.service += ''.join(f'\nvk-source frame={i} eye={i % 2} image=0 rgba0=(255,255,255,255) rgbaC=(255,0,0,255)'
                                for i in range(24))

    def test_gles_flip_detected(self):
        self.gles()
        self.service = self.service.replace('rgba0=(255,255,255,255)', 'rgba0=(255,0,0,255)', 1)
        with self.assertRaisesRegex(ValueError, 'vertically flipped'):
            self.check()

    def test_gles_valid(self):
        self.gles()
        self.assertEqual(self.check()['graphics'], 'gles')

    def test_gles_needs_shared_event_ordering(self):
        self.gles()
        self.client = self.client.replace('release ordered by a Metal shared event', 'release ordered by luck')
        with self.assertRaisesRegex(ValueError, 'GPU-ordered GLES handoff'):
            self.check()

    def test_gles_adapter_failure(self):
        self.gles()
        self.client += 'gles-metal: swapchain layer copy failed\n'
        with self.assertRaisesRegex(ValueError, 'adapter reported a failure'):
            self.check()

    def test_gles_array_needs_copy_path(self):
        self.gles()
        self.client = self.client.replace('gles-metal: array swapchain', 'array swapchain')
        with self.assertRaisesRegex(ValueError, 'layer-copy path'):
            self.check()

    def test_gles_has_no_native_control(self):
        self.gles()
        self.manifest['mode'] = 'native'
        with self.assertRaisesRegex(ValueError, 'no native control'):
            self.check()

    def foveated(self):
        self.gles()
        self.manifest.update(layout='separate', gles_foveation=True)
        self.client = self.client.replace('chain=0 images=3 layers=2',
            'chain=0 images=3 layers=1\nquest-render: chain=1 images=3 layers=1')
        self.client += 'quest-render: reuse chain=1 used=3 repeated=3\n'
        self.client += ('gles-metal: Zink direct swapchain: imported runtime image\n'
            'gles-metal: Monado map view=0 revision=2 enabled=1 logical=512x512 physical=288x288\n'
            'gles-metal: Monado map view=1 revision=2 enabled=1 logical=512x512 physical=288x288\n'
            'MESA: info: kk-monado: rate mapped pass 512x512 physical 288x288\n')
        self.service = self.service.replace('rgba0=(255,255,255,255)', 'rgba0=(255,0,0,255)')

    def test_foveated_valid(self):
        self.foveated()
        self.assertTrue(self.check()['pass'])

    def test_foveated_needs_both_eyes(self):
        self.foveated()
        self.client = self.client.replace('Monado map view=1', 'Monado map view=0')
        with self.assertRaisesRegex(ValueError, 'per-eye Monado'):
            self.check()

    def test_foveated_needs_reduction(self):
        self.foveated()
        self.client = self.client.replace('physical=288x288', 'physical=512x512')
        with self.assertRaisesRegex(ValueError, 'reduce the physical'):
            self.check()

    def test_foveated_needs_driver_application(self):
        self.foveated()
        self.client = self.client.replace('kk-monado: rate mapped pass', 'driver did nothing')
        with self.assertRaisesRegex(ValueError, 'did not apply'):
            self.check()

    def test_simulated_gaze_must_move(self):
        self.foveated()
        self.manifest['simulated_gaze'] = True
        self.client += ('gles-metal: Monado eye state result=0 valid=1 centres=0.1,0.2/0.1,0.2\n' * 24)
        with self.assertRaisesRegex(ValueError, 'gaze did not move'):
            self.check()

    def test_simulated_gaze_must_change_maps(self):
        self.foveated()
        self.manifest['simulated_gaze'] = True
        self.client += ''.join(f'gles-metal: Monado eye state result=0 valid=1 centres={i / 100},0.2/0,0\n'
                               for i in range(24))
        with self.assertRaisesRegex(ValueError, 'change Monado rate maps'):
            self.check()


if __name__ == '__main__':
    unittest.main()
