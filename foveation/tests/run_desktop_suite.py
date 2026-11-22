#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Run the pinned foveation desktop regressions in a prepared cloned runtime."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--wine', required=True, type=Path)
    parser.add_argument('--prefix', required=True, type=Path)
    parser.add_argument('--runtime', required=True, type=Path)
    parser.add_argument('--build', required=True, type=Path)
    parser.add_argument('--source', required=True, type=Path)
    parser.add_argument('--fixtures', required=True, type=Path)
    parser.add_argument('--library', type=Path, default=ROOT / 'build/foveation-v0.1.0')
    parser.add_argument('--kk-icd', type=Path)
    parser.add_argument('--zink', type=Path)
    parser.add_argument('--gles-binaries', type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--angular', action='store_true', help='Exercise the Monado v5 angular provider')
    parser.add_argument('--angular-profile', choices=['smoothstep', 'gaussian-clamped', 'gaussian-floor', 'gaussian-core'])
    parser.add_argument('--sigma-degrees', type=float)
    parser.add_argument('--projection-geometry', type=Path)
    args = parser.parse_args()
    if (args.angular_profile or args.sigma_degrees is not None) and not args.angular:
        parser.error('profile/sigma options require --angular')
    wine, prefix = args.wine.resolve(), args.prefix.resolve()
    if wine.parent != prefix.parent or not (wine.parent / 'preparation.json').is_file():
        parser.error('Supply a Wine runtime/prefix clone created by prepare_offscreen.py')
    if any([args.kk_icd, args.zink, args.gles_binaries]) and not all([args.kk_icd, args.zink, args.gles_binaries]):
        parser.error('--kk-icd, --zink and --gles-binaries must be supplied together')
    lock = json.loads((ROOT / 'foveation/dependency.json').read_text())
    receipt = json.loads((args.library / 'threshold-foveation.json').read_text())
    if receipt['commit'] != lock['commit']:
        parser.error('Installed shared library does not match dependency.json')
    for name, expected in receipt['sha256'].items():
        if sha(args.library / name) != expected:
            parser.error(f'Installed library receipt mismatch: {name}')
    integration = json.loads((ROOT / 'foveation/integration.json').read_text())
    source_tree = subprocess.check_output(['git', '-C', str(args.source), 'write-tree'], text=True).strip()
    pinned = integration['sources']['monado']['commit']
    allowed = {subprocess.check_output(['git', '-C', str(args.source), 'rev-parse', pinned + '^{tree}'],
                                       text=True).strip()}
    if not args.kk_icd: allowed.add(integration['monado']['lookup_tree'])
    if source_tree not in allowed or subprocess.run(['git', '-C', str(args.source), 'diff', '--quiet']).returncode:
        parser.error('Monado source differs from the tested integration lock; KK/GLES requires the unified-buffer prerequisite')
    args.output.mkdir(parents=True, exist_ok=False)
    output = args.output.resolve()
    rows = []
    files = [wine / 'lib/wine/x86_64-unix/wineopenxr.so', wine / 'lib/wine/x86_64-unix/winemetal.so',
             wine / 'lib/wine/x86_64-windows/d3d11.dll', args.runtime.resolve(),
             args.build / 'src/xrt/targets/service/monado-service',
             (args.runtime.parent / json.loads(args.runtime.read_text())['runtime']['library_path']).resolve(), ROOT / 'build/foveation-tests/dxmt-monado-probe.exe',
             ROOT / 'build/foveation-tests/monado-fault-runtime.dylib']
    before = {str(p.resolve()): sha(p) for p in files}

    def run(name, command, env=None, validation=None):
        start = time.monotonic()
        with (output / f'{name}.log').open('w') as log:
            result = subprocess.run([str(x) for x in command], env=env, cwd=ROOT,
                                    stdout=log, stderr=subprocess.STDOUT, timeout=300)
        passed = result.returncode == 0
        if validation:
            report = output / validation
            value = json.loads(report.read_text()) if report.is_file() else {}
            passed = passed and bool(value.get('passed', value.get('pass', False)))
        if name in {'library', 'library-rosetta', 'monado-cache', 'monado-angular-metal'}:
            log_text = (output / f'{name}.log').read_text()
            passed = passed and 'Skipped' not in log_text and 'SKIP:' not in log_text and 'all test cases were skipped' not in log_text.lower()
        rows.append(dict(case=name, passed=passed, exit=result.returncode, seconds=round(time.monotonic() - start, 2)))
        (output / 'validation.json').write_text(json.dumps(dict(passed=all(x['passed'] for x in rows),
              cases=rows, angular=args.angular, angular_profile=args.angular_profile, sigma_degrees=args.sigma_degrees, library=lock, monado_source_tree=source_tree, integration=integration, sha256=before, headset=False, benchmark=False), indent=2) + '\n')
        print(('PASS ' if passed else 'FAIL ') + name, flush=True)
        if not passed: raise RuntimeError(f'{name} failed; see {output / (name + ".log")}')

    run('library', ['ctest', '--test-dir', receipt['build'], '--output-on-failure'])
    run('library-rosetta', ['arch', '-x86_64', Path(receipt['build']) / 'test_metal'])
    run('monado-cache', [args.build / 'tests/tests_metal_foveation_cache'])
    run('monado-policy', [args.build / 'tests/tests_foveation_openxr'])
    run('monado-angular-policy', [args.build / 'tests/tests_foveation_angular'])
    run('monado-angular-metal', [args.build / 'tests/tests_metal_foveation_angular'])
    common = [sys.executable, ROOT / 'foveation/tests/run_dxmt_monado.py', '--wine', wine, '--prefix', prefix,
              '--runtime', args.runtime.resolve(), '--build', args.build.resolve(), '--source', args.source.resolve()]
    if args.angular: common += ['--angular']
    if args.angular_profile: common += ['--angular-profile', args.angular_profile]
    if args.sigma_degrees is not None: common += ['--sigma-degrees', str(args.sigma_degrees)]
    if args.projection_geometry: common += ['--projection-geometry', args.projection_geometry.resolve()]
    cases = [
        ('fixed', ['--fixed']),
        ('resize-gaze-loss', ['--dynamic', '--gaze-loss']),
        ('lookup-retry', ['--fixed', '--fault', 'lookup-error']),
        ('invalid-map', ['--fixed', '--fault', 'invalid-map']),
        ('disable-reenable', ['--fixed', '--fault', 'disabled']),
        ('depth-msaa2', ['--fixed', '--depth', '--samples', '2']),
        ('depth-msaa4', ['--fixed', '--depth', '--samples', '4']),
        ('settings-negative', ['--fixed', '--disable-read']),
    ]
    for name, flags in cases:
        run(name, common + ['--output', output / name] + flags, validation=f'{name}/validation.json')
    run('dxmt-regressions', [sys.executable, ROOT / 'foveation/tests/run_dxmt_offscreen.py', '--wine', wine,
                           '--prefix', prefix, '--fixtures', args.fixtures.resolve(), '--output', output / 'dxmt-regressions'],
        validation='dxmt-regressions/validation.json')
    if args.kk_icd:
        env = dict(os.environ, KL_GLFB_BACKEND='zink', KL_ZINK_DIR=str(args.zink.resolve()),
                   QXR_RENDER_LARGE='1', QXR_GLES_FOVEATION='1', QXR_GLES_FOVEATION_TRACE='1',
                   KK_METAL_FOVEATION='1', KK_FDM_DEBUG='1', MESA_KK_EXPERIMENTAL='custom_border')
        run('gles', [sys.executable, ROOT / 'android/run-render.py', '--output', output / 'gles', '--graphics', 'gles',
                     '--layout', 'separate', '--simulated-gaze', '--build', args.build.resolve(),
                     '--binaries', args.gles_binaries.resolve(), '--icd', args.kk_icd.resolve()], env,
            validation='gles/validation.json')
        env.update(VK_DRIVER_FILES=str(args.kk_icd.resolve()), MESA_KK_EXPERIMENTAL='fdm')
        run('explicit-fdm', [ROOT / 'build/foveation-tests/explicit-fdm-precedence',
                            Path.home() / 'Code/alyx-native/kk-tests/fdm', '--subsampled'], env)
    after = {str(p.resolve()): sha(p) for p in files}
    if before != after:
        report = json.loads((output / 'validation.json').read_text())
        report.update(passed=False, error='Test artifacts changed during the suite', sha256_after=after)
        (output / 'validation.json').write_text(json.dumps(report, indent=2) + '\n')
        raise RuntimeError(report['error'])
    print('PASS desktop consolidation suite', flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
