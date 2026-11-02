# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
import struct
import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from remote_input import packet, RemoteInput


class RemoteProtocolTests(unittest.TestCase):
    def test_wire_layout_and_handed_values(self):
        data = packet(1)
        self.assertEqual(len(data), 376)
        self.assertEqual(data[:8], b'mndrmt3\0')
        for start, trigger, stick in [(136, .25, (-.5, .25)), (256, .75, (.5, -.25))]:
            self.assertEqual(struct.unpack_from('<f', data, start + 72)[0], trigger)
            self.assertEqual(struct.unpack_from('<2f', data, start + 84), stick)
            self.assertTrue(data[start + 105])
        self.assertEqual(struct.unpack_from('<f', data, 136 + 16)[0], -.25)
        self.assertEqual(struct.unpack_from('<f', data, 256 + 16)[0], .25)

    def test_loss_recovery_and_neutralization(self):
        lost, recovered = packet(3), packet(4)
        self.assertTrue(lost[136 + 105])
        self.assertFalse(lost[256 + 105])
        self.assertTrue(recovered[256 + 105])
        self.assertEqual(struct.unpack_from('<f', packet(0), 256 + 72)[0], 0)

    def test_app_motion_and_trigger_are_right_hand_only(self):
        data = packet(0, True, .125)
        self.assertEqual(struct.unpack_from('<f', data, 136 + 72)[0], 0)
        self.assertEqual(struct.unpack_from('<f', data, 256 + 72)[0], 1)
        self.assertEqual(struct.unpack_from('<f', data, 136 + 16)[0], -.25)
        self.assertEqual(struct.unpack_from('<f', data, 256 + 16)[0], .375)

    def test_acknowledgements_cannot_skip_or_duplicate_phases(self):
        sender = RemoteInput(0, Path('/unused'))
        sender.on_line('quest-input: observed phase=2')
        self.assertEqual(sender.observed, [])
        for i in range(5):
            sender.on_line(f'quest-input: observed phase={i}')
        sender.on_line('quest-input: observed phase=4')
        self.assertEqual(sender.observed, list(range(5)))


if __name__ == '__main__':
    unittest.main()
