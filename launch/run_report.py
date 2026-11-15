#!/usr/bin/env python3
# Copyright 2026, Nick Kennedy
# SPDX-License-Identifier: MIT
"""Frame-timing summary of a threshold-run run (or an older alyx-native headset run).

usage: run_report.py RUN [--json] [--profile PROFILE.json]

Reads the game's own xrizer GPU trace (RUN/xrizer-gpu.csv) and the Monado
service timing traces for the session: RUN/monado-timing (linked by ./play),
or, for runs made before threshold-run, the installed service's trace whose files
were written during the run (~/Library/Logs/Monado/timing).

Measures, after the first minute (menus and the first load):
  game frames/s and frame interval   from xrizer's client frame intervals
  game GPU span                      xrizer's queue timestamps; includes queue waits
  fresh frames/s and reuse           the compositor's source selection: how many
                                     refreshes showed a new game frame
  app margin                         Monado's adaptive application pacing margin
When the run's profile has a report_reference (a reference session's figures), they are printed
alongside for comparison.
"""
import argparse
import csv
import json
import os
from pathlib import Path
import statistics
import sys

SERVICE_TIMING = Path.home() / 'Library/Logs/Monado/timing'
REFRESH_MS = 11.122208  # PS VR2 at 90 Hz
SKIP_S = 60


def pct(values, p):
    values = sorted(values)
    if not values:
        return float('nan')
    k = (len(values) - 1) * p
    lo = int(k)
    hi = min(lo + 1, len(values) - 1)
    return values[lo] + (values[hi] - values[lo]) * (k - lo)



def complete(reader, *fields):
    """Rows whose given fields are all numbers. The last row of a trace is often cut short:
    the service may still be writing it (a run that ended in a crash) or have been killed."""
    for row in reader:
        try:
            for name in fields:
                float(row[name])
        except (TypeError, ValueError, KeyError):
            continue
        yield row

def game_side(run):
    path = run / 'xrizer-gpu.csv'
    if not path.is_file():
        return None
    with path.open() as f:
        rows = [r for r in complete(csv.DictReader(f), 'system_seconds', 'client_interval_ms', 'pre_submit_gpu_ms')
                if float(r['system_seconds']) >= SKIP_S]
    if len(rows) < 100:
        return None
    t = [float(r['system_seconds']) for r in rows]
    interval = [float(r['client_interval_ms']) for r in rows]
    gpu = [float(r['pre_submit_gpu_ms']) for r in rows]
    return {'minutes': (t[-1] - t[0]) / 60, 'game_fps': len(rows) / (t[-1] - t[0]),
            'interval_p50_ms': pct(interval, .5), 'interval_p95_ms': pct(interval, .95),
            'interval_p99_ms': pct(interval, .99), 'gaps_over_50ms': sum(x > 50 for x in interval),
            'gpu_p50_ms': pct(gpu, .5), 'gpu_p95_ms': pct(gpu, .95),
            'gpu_over_refresh_pct': 100 * sum(x > REFRESH_MS for x in gpu) / len(gpu)}


def service_trace(run):
    """Return {kind: path} for the service's timing CSVs covering this run."""
    linked = run / 'monado-timing'
    if linked.is_dir():
        files = list(linked.glob('monado_psvr2_*_*.csv'))
    else:
        manifest = run / 'launch-manifest.json'
        if not manifest.is_file() or not SERVICE_TIMING.is_dir():
            return {}
        started = json.loads(manifest.read_text()).get('started_unix')
        ended = manifest.stat().st_mtime
        if not started:
            return {}
        files = [p for p in SERVICE_TIMING.glob('monado_psvr2_*_app_pacing.csv')
                 if p.stat().st_mtime >= started and p.stat().st_birthtime <= ended]
        if not files:
            return {}
        # The service whose application trace is largest served the game.
        pid = max(files, key=lambda p: p.stat().st_size).name.split('_')[2]
        files = list(SERVICE_TIMING.glob(f'monado_psvr2_{pid}_*.csv'))
    by_pid = {}
    for path in files:
        parts = path.stem.split('_', 3)
        by_pid.setdefault(parts[2], {})[parts[3]] = path
    if not by_pid:
        return {}
    return max(by_pid.values(), key=lambda kinds: kinds.get('app_pacing', Path('/')).stat().st_size
               if 'app_pacing' in kinds else 0)


def compositor_side(trace):
    if 'app_pacing' not in trace or 'reprojection_source' not in trace:
        return None
    with trace['app_pacing'].open() as f:
        done = [r for r in complete(csv.DictReader(f), 'event_ns', 'margin_ns') if r['event'] == 'gpu_done']
    if len(done) < 100:
        return None
    start = int(done[0]['event_ns']) + SKIP_S * 1_000_000_000
    end = int(done[-1]['event_ns']) - 5_000_000_000
    margin = [int(r['margin_ns']) / 1e6 for r in done if start <= int(r['event_ns']) <= end]
    with trace['reprojection_source'].open() as f:
        source = [r for r in complete(csv.DictReader(f), 'system_display_time_ns')
                  if r['source_valid'] == '1' and r['focused'] == '1'
                  and start <= int(r['system_display_time_ns']) <= end]
    if len(source) < 100:
        return None
    fresh = sum(r['source_changed'] == '1' for r in source)
    span = (int(source[-1]['system_display_time_ns']) - int(source[0]['system_display_time_ns'])) / 1e9
    result = {'fresh_fps': fresh / span, 'reuse_pct': 100 * (len(source) - fresh) / len(source),
              'margin_p50_ms': pct(margin, .5), 'margin_p95_ms': pct(margin, .95),
              'margin_at_ceiling_pct': 100 * sum(x >= 9.99 for x in margin) / len(margin) if margin else 0.0,
              'service_trace': str(trace['app_pacing'].parent / trace['app_pacing'].name.rsplit('_', 2)[0])}
    if 'compositor_gpu' in trace:
        with trace['compositor_gpu'].open() as f:
            gpu = [(int(r['end_ns']) - int(r['start_ns'])) / 1e6 for r in complete(csv.DictReader(f), 'start_ns', 'end_ns')
                   if start <= int(r['start_ns']) <= end]
        result.update(compositor_gpu_p50_ms=pct(gpu, .5), compositor_gpu_p95_ms=pct(gpu, .95))
    return result


def report(run):
    run = Path(run).resolve()
    result = {'run': str(run), 'skip_first_s': SKIP_S}
    game = game_side(run)
    if game:
        result.update(game)
    compositor = compositor_side(service_trace(run))
    if compositor:
        result.update(compositor)
    return result


def reference_for(run, profile_path=None):
    """The reference figures from the run's profile (run.json names it), or from profile_path."""
    path = profile_path
    if path is None and (Path(run) / 'run.json').is_file():
        path = json.loads((Path(run) / 'run.json').read_text()).get('profile_path')
    if not path or not Path(path).is_file():
        return None
    return json.loads(Path(path).read_text()).get('report_reference')


def describe(result, ref=None):
    def vs(text):
        return f' ({text})' if ref else ''
    lines = []
    if 'game_fps' in result:
        lines.append(f"{result['minutes']:.1f} min after the first minute: game {result['game_fps']:.1f} frames/s"
                     + vs(f"reference {ref['game_fps']:.1f}" if ref else '')
                     + f"; frame interval p95 {result['interval_p95_ms']:.1f} ms, p99 {result['interval_p99_ms']:.1f} ms"
                     + vs(f"reference {ref['interval_p95_ms']:.1f} / {ref['interval_p99_ms']:.1f}" if ref else '')
                     + f"; {result['gaps_over_50ms']} gaps over 50 ms")
        lines.append(f"game GPU span median {result['gpu_p50_ms']:.2f} ms, p95 {result['gpu_p95_ms']:.2f} ms, "
                     f"{result['gpu_over_refresh_pct']:.1f}% over one refresh"
                     + vs(f"reference {ref['gpu_p50_ms']:.2f} / {ref['gpu_p95_ms']:.2f} ms, "
                          f"{ref['gpu_over_refresh_pct']:.1f}%" if ref else ''))
    else:
        lines.append('no game GPU trace (xrizer-gpu.csv) long enough to summarise')
    if 'fresh_fps' in result:
        lines.append(f"headset: {result['fresh_fps']:.1f} fresh frames/s, {result['reuse_pct']:.1f}% of refreshes "
                     "reused the previous frame"
                     + vs(f"reference {ref['fresh_fps']:.1f}/s, {ref['reuse_pct']:.1f}%" if ref else '')
                     + f"; app margin median {result['margin_p50_ms']:.1f} ms, at its 10 ms ceiling "
                     f"{result['margin_at_ceiling_pct']:.1f}% of frames")
    else:
        lines.append('no Monado service trace found for this run')
    if ref and ref.get('label'):
        lines.append(f"reference: {ref['label']}")
    return '\n'.join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('run', type=Path)
    parser.add_argument('--json', action='store_true')
    parser.add_argument('--profile', type=Path, help="profile whose report_reference to compare with "
                        "(default: the run's own, from run.json)")
    args = parser.parse_args()
    if not args.run.is_dir():
        parser.error('no such run directory: ' + str(args.run))
    result = report(args.run)
    print(json.dumps(result, indent=2) if args.json else describe(result, reference_for(args.run, args.profile)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
