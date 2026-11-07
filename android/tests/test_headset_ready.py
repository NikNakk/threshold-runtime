# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from headset_ready import service_readiness, wait_for_headset


class StartupLog:
    def __init__(self, snapshots):
        self.snapshots = iter(snapshots)
        self.last = ''

    def read_text(self):
        self.last = next(self.snapshots, self.last)
        return self.last

    def __str__(self):
        return 'service.log'


class HeadsetReadinessTests(unittest.TestCase):
    def test_tracking_device_is_not_display_readiness(self):
        self.assertEqual(service_readiness('Using builder psvr2\nPS VR2 HMD')[0], 'waiting')

    def test_late_fallback_is_rejected(self):
        log = StartupLog(['Using builder psvr2',
            "Using builder psvr2\nCould not find a display named 'PS VR2'\nDebug image target used"])
        with self.assertRaisesRegex(RuntimeError, 'macOS display'):
            wait_for_headset(log, sleep=lambda _: None)

    def test_waits_for_completed_compositor_startup(self):
        sleeps = []
        log = StartupLog(['Using builder psvr2', 'Using builder psvr2\nDoing warm start, 0 active app sessions'])
        self.assertIn('confirmed', wait_for_headset(log, sleep=sleeps.append))
        self.assertEqual(len(sleeps), 1)

    def test_fallback_wins_over_later_warm_start(self):
        log = 'Using builder psvr2\nDebug image target used\nDoing warm start'
        self.assertEqual(service_readiness(log)[0], 'rejected')

    def test_simulated_devices_are_rejected(self):
        self.assertEqual(service_readiness('Using builder simulated\nDoing warm start')[0], 'rejected')

    def test_startup_timeout_is_failure(self):
        ticks = iter([0, 2])
        with self.assertRaisesRegex(RuntimeError, 'did not finish startup'):
            wait_for_headset(StartupLog(['Using builder psvr2']), timeout=1, clock=lambda: next(ticks))


if __name__ == '__main__':
    unittest.main()
