#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""Tests for run_report.py.  python3 launch/test_run_report.py"""
import csv
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('run_report', HERE / 'run_report.py')
rr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rr)


class Report(unittest.TestCase):
    def test_incomplete_rows_are_skipped(self):
        text = 'frame_id,start_ns,end_ns,when_ns\n1,10,20,30\n2,40\n3,,60,70\n4,80,90,100\n'
        rows = list(rr.complete(csv.DictReader(io.StringIO(text)), 'start_ns', 'end_ns'))
        self.assertEqual([r['frame_id'] for r in rows], ['1', '4'])

    def test_run_whose_last_trace_row_is_cut_short(self):
        with tempfile.TemporaryDirectory() as tmp:
            run = Path(tmp)
            timing = run / 'monado-timing'
            timing.mkdir()
            prefix = 'monado_psvr2_42_'
            ns = 1_000_000_000
            with (timing / f'{prefix}app_pacing.csv').open('w') as f:
                f.write('event,event_ns,margin_ns\n')
                for i in range(200 * 90):
                    f.write(f'gpu_done,{i * 11_111_111 + ns},3000000\n')
                f.write('gpu_done,123')                      # cut short
            with (timing / f'{prefix}reprojection_source.csv').open('w') as f:
                f.write('system_display_time_ns,source_valid,source_changed,focused\n')
                for i in range(200 * 90):
                    f.write(f'{i * 11_111_111 + ns},1,{int(i % 10 != 0)},1\n')
                f.write('99,1')
            with (timing / f'{prefix}compositor_gpu.csv').open('w') as f:
                f.write('frame_id,start_ns,end_ns,when_ns\n')
                for i in range(200 * 90):
                    t = i * 11_111_111 + ns
                    f.write(f'{i},{t},{t + 500_000},{t}\n')
                f.write('055574291,63486055999166,63486066159333')   # the row that broke the report
            result = rr.report(run)
            self.assertAlmostEqual(result['reuse_pct'], 10, delta=0.5)
            self.assertAlmostEqual(result['compositor_gpu_p50_ms'], 0.5, places=3)
            self.assertIn('fresh frames/s', rr.describe(result))


if __name__ == '__main__':
    unittest.main()
