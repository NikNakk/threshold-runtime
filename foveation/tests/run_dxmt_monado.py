#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Run the Monado-owned DXMT map provider in an isolated simulated service."""
import argparse
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]


def client():
    wine = Path(os.environ['TF_PROVIDER_WINE'])
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(('DXMT_', 'MWXR_', 'DYLD_', 'OXR_')) and k != 'WINEDLLOVERRIDES'}
    env.update(WINEPREFIX=os.environ['TF_PROVIDER_PREFIX'], WINEARCH='win64', WINEDEBUG=os.environ.get('TF_PROVIDER_WINEDEBUG', '-all'),
               WINESERVER=str(wine / 'bin/wineserver'), WINEDLLPATH=str(wine / 'lib/wine'), WINEDLLOVERRIDES='wineopenxr=b',
               DYLD_FALLBACK_LIBRARY_PATH=f'{wine}/lib/wine/x86_64-unix:{wine}/lib',
               MWXR_NATIVE_RUNTIME_JSON=os.environ['TF_PROVIDER_RUNTIME'],
               MWXR_GAZE_FOVEATION='.3', MWXR_FOVEATION_PROVIDER=os.environ.get('TF_PROVIDER_KIND', 'monado'), MWXR_FOVEATION_TRACE='1',
               DXMT_RATE_MAP_POSITION='1', DXMT_RATE_MAP_READ=os.environ.get('TF_PROVIDER_READ', '1'),
               DXMT_STAY_WARPED='external', MWXR_DXMT_FRAME_BOUNDARY='1', DXMT_LAYOUT_AUDIT='1',
               DXMT_LAYOUT_AUDIT_START_FRAME='35', DXMT_LAYOUT_AUDIT_FRAME_COUNT='70',
               OXR_DEBUG_FOVEATION_BINDING='1', MTL_DEBUG_LAYER='1')
    if os.environ.get('TF_PROVIDER_PROFILE_NAME'):
        env['MWXR_ANGULAR_PROFILE'] = os.environ['TF_PROVIDER_PROFILE_NAME']
    if os.environ.get('TF_PROVIDER_SIGMA'):
        env['MWXR_ANGULAR_SIGMA_DEGREES'] = os.environ['TF_PROVIDER_SIGMA']
    if int(os.environ.get('TF_PROVIDER_SAMPLES', '1')) > 1 or os.environ.get('TF_PROVIDER_DEPTH'):
        env['DXMT_RATE_MAP_ATTACHMENT_PROBE'] = '1'
    if os.environ.get('TF_PROVIDER_TIMING') and not os.environ.get('TF_PROVIDER_AUDIT'):
        env.update(MTL_DEBUG_LAYER='0', DXMT_LAYOUT_AUDIT='0', OXR_DEBUG_FOVEATION_BINDING='0', MWXR_FOVEATION_TRACE='0')
    if os.environ.get('TF_PROVIDER_LEGACY'):
        env.pop('MWXR_FOVEATION_PROVIDER', None)
    if os.environ.get('TF_PROVIDER_BASELINE'):
        env.pop('MWXR_GAZE_FOVEATION', None)
        env.pop('MWXR_FOVEATION_PROVIDER', None)
    if os.environ.get('TF_PROVIDER_FIXED') == '1':
        env['MWXR_GAZE_FOVEATION_FIXED'] = '1'
    return subprocess.run([str(wine / 'bin/wine'), str(ROOT / 'build/foveation-tests/dxmt-monado-probe.exe')],
                          env=env, timeout=75).returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--wine', required=True, type=Path)
    parser.add_argument('--prefix', required=True, type=Path)
    parser.add_argument('--runtime', required=True, type=Path, help='x86_64 Monado manifest')
    parser.add_argument('--build', required=True, type=Path, help='arm64 Monado service build')
    parser.add_argument('--source', type=Path, default=ROOT / 'build/monado-quest-gaze')
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--fixed', action='store_true')
    parser.add_argument('--angular', action='store_true', help='Use the v5 legacy-equivalent angular policy')
    parser.add_argument('--angular-profile', choices=['smoothstep', 'gaussian-clamped', 'gaussian-floor', 'gaussian-core'])
    parser.add_argument('--sigma-degrees', type=float)
    parser.add_argument('--shader-iterations', type=int, default=0, help='Optional dependent ALU loop, 0..256; original gradient at zero')
    parser.add_argument('--draws', type=int, default=25)
    parser.add_argument('--projection-geometry', type=Path, help='Use extracted driver geometry.json for submitted render FOVs')
    parser.add_argument('--legacy', action='store_true', help='Equivalent angular bridge-provider timing control')
    parser.add_argument('--timing', action='store_true')
    parser.add_argument('--audit-control', action='store_true', help='Keep validation/audits on; timing numbers then are diagnostic only')
    parser.add_argument('--profile', action='store_true')
    parser.add_argument('--baseline', action='store_true')
    parser.add_argument('--dynamic', action='store_true')
    parser.add_argument('--samples', choices=[1, 2, 4], type=int, default=1)
    parser.add_argument('--depth', action='store_true')
    parser.add_argument('--gaze-loss', action='store_true')
    parser.add_argument('--fault', choices=['lookup-error', 'invalid-map', 'disabled'])
    parser.add_argument('--expect-old-failure', action='store_true')
    parser.add_argument('--expect-unsupported-runtime', action='store_true')
    parser.add_argument('--disable-read', action='store_true', help='Negative control: reject missing DXMT read/layout integration')
    args = parser.parse_args()
    if not 0 <= args.shader_iterations <= 256 or not 1 <= args.draws <= 1000:
        parser.error('shader iterations must be 0..256 and draws 1..1000')
    if (args.angular_profile or args.sigma_degrees is not None) and not args.angular:
        parser.error('profile/sigma options require --angular')
    if args.sigma_degrees is not None and args.angular_profile not in ['gaussian-clamped', 'gaussian-floor', 'gaussian-core']:
        parser.error('sigma requires a Gaussian angular profile')
    if args.sigma_degrees is not None and (not math.isfinite(args.sigma_degrees) or not .25 <= args.sigma_degrees <= 180):
        parser.error('sigma must be finite and .25..180 degrees')
    if args.legacy and (not args.timing or args.angular or args.baseline):
        parser.error('--legacy requires --timing and excludes --angular/--baseline')
    args.output.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, TF_PROVIDER_WINE=str(args.wine.resolve()), TF_PROVIDER_PREFIX=str(args.prefix.resolve()),
               TF_PROVIDER_RUNTIME=str(args.runtime.resolve()), TF_PROVIDER_FIXED='1' if args.fixed else '0',
               TF_PROVIDER_READ='0' if args.disable_read else '1')
    env['TF_PROVIDER_SAMPLES'] = str(args.samples)
    if args.angular: env['TF_PROVIDER_KIND'] = 'monado-angular'
    if args.legacy: env['TF_PROVIDER_LEGACY'] = '1'
    env['TF_PROVIDER_SHADER_ITERATIONS'] = str(args.shader_iterations)
    env['TF_PROVIDER_DRAWS'] = str(args.draws)
    if args.angular_profile: env['TF_PROVIDER_PROFILE_NAME'] = args.angular_profile
    if args.sigma_degrees is not None: env['TF_PROVIDER_SIGMA'] = str(args.sigma_degrees)
    geometry = json.loads(args.projection_geometry.read_text()) if args.projection_geometry else None
    if geometry:
        fovs = geometry['fov_degrees']
        if len(fovs) != 2 or any(len(v) != 4 or any(not math.isfinite(float(x)) for x in v) for v in fovs):
            parser.error('geometry must contain two finite four-angle FOVs')
        env['TF_PROVIDER_PROJECTION_FOVS'] = ','.join(str(math.radians(x)) for v in fovs for x in v)
    if args.timing: env['TF_PROVIDER_TIMING'] = '1'
    if args.audit_control: env['TF_PROVIDER_AUDIT'] = '1'
    if args.baseline: env['TF_PROVIDER_BASELINE'] = '1'
    if args.dynamic: env['TF_PROVIDER_DYNAMIC'] = '1'
    if args.depth: env['TF_PROVIDER_DEPTH'] = '1'
    if args.gaze_loss: env['TF_PROVIDER_GAZE_LOSS'] = '1'
    if args.fault or args.profile:
        real = json.loads(args.runtime.read_text())['runtime']['library_path']
        real = (args.runtime.parent / real).resolve()
        shim = ROOT / 'build/foveation-tests/monado-fault-runtime.dylib'
        manifest = args.output.resolve() / 'fault-runtime.json'
        manifest.write_text(json.dumps({'file_format_version': '1.0.0', 'runtime': {'library_path': str(shim)}}))
        env.update(TF_PROVIDER_RUNTIME=str(manifest), TF_MONADO_REAL_RUNTIME=str(real))
        if args.fault: env['TF_PROVIDER_FAULT'] = args.fault
        if args.profile: env['TF_PROVIDER_PROFILE'] = '1'
    command = [sys.executable, str(args.source / 'scripts/macos/run-gpu-sync-service.py'),
               '--build', str(args.build.resolve()), '--output', str(args.output.resolve()),
               '--client-timeout', '90', '--service-env', 'XRT_SIMULATED_EYE_GAZE=1',
               '--client', sys.executable, str(Path(__file__).resolve()), 'client']
    if args.timing: command += ['--benchmark']
    if args.gaze_loss: command += ['--service-env', 'XRT_SIMULATED_EYE_GAZE_LOSS=1']
    result = subprocess.run(command, env=env)
    log = (args.output / 'client.txt').read_text()
    bindings = re.findall(r'xrEndFrame foveation:[^\n]+enabled=(\d+)', log)
    targets = re.findall(r'Monado map provider target=(\d+x\d+) physical=(\d+x\d+) revision=(\d+)', log)
    passed = result.returncode == 0 and 'PASS provider session recreation' in log
    passed = passed and len(bindings) >= 4 and set(bindings) == {'0'}
    passed = passed and 'follows the scene at 768x384' in log and any(x[0] == '768x384' for x in targets)
    mapped_scene = bool(re.search(r'LAYOUT pass[^\n]+width=768 height=384[^\n]+mapped=1', log))
    ordinary_output = bool(re.search(r'LAYOUT pass[^\n]+width=1024 height=512[^\n]+mapped=0', log))
    passed = passed and mapped_scene and ordinary_output
    if not args.fixed and not args.disable_read:
        passed = passed and len({x[2] for x in targets}) > 1
    if args.disable_read:
        passed = result.returncode != 0 and 'FAIL create(&ci, &instance): -8' in log and 'Monado provider requires' in log and not targets
    if args.expect_unsupported_runtime:
        passed = result.returncode != 0 and 'FAIL create(&ci, &instance): -7' in log and not targets
    if args.fault:
        injected = re.search(r'TF_FAULT inject=[^\n]+native_acquires=(\d+)', log)
        recovered = re.search(r'TF_FAULT recovered[^\n]+native_acquires=(\d+)', log)
        passed = passed and injected is not None and recovered is not None
        if args.fault != 'disabled':
            passed = passed and 'PASS failed provider acquire preserves index and retry succeeds' in log
            passed = passed and injected is not None and recovered is not None and injected[1] == recovered[1]
        if args.expect_old_failure:
            passed = result.returncode != 0 and 'index == 0xdeadbeef' in log and injected is not None
    if args.dynamic:
        passed = passed and any(x[0] == '640x320' for x in targets)
        passed = passed and bool(re.search(r'LAYOUT pass[^\n]+width=640 height=320[^\n]+mapped=1', log))
    if args.depth or args.samples > 1:
        passed = passed and bool(re.search(rf'LAYOUT pass[^\n]+width=768 height=384[^\n]+samples={args.samples} depth=1 mapped=1', log))
    if args.gaze_loss:
        states = re.findall(r'Monado map provider[^\n]+valid=(\d+)', log)
        passed = passed and '0' in states and '1' in states and any(a == '0' and b == '1' for a, b in zip(states, states[1:]))
    timing_rows = re.findall(r'PROBE_TIMING frame=(\d+) gpu_us=([\d.]+) acquire_us=([\d.]+)', log)
    if args.timing:
        passed = result.returncode == 0 and 'PASS provider session recreation' in log and len(timing_rows) == 130
        if args.baseline: passed = passed and not targets
        elif args.legacy: passed = passed and 'gaze foveation outer=0.30' in log
        else: passed = passed and ('Monado map provider active' in log or 'Monado angular map provider active' in log or any(x[0] == '768x384' for x in targets))
    if args.audit_control: passed = passed and mapped_scene and ordinary_output
    cpu_rows = re.findall(r'TF_CPU updates=(\d+) update_ns=(\d+) lookups=(\d+) lookup_ns=(\d+) eyes=(\d+) eye_ns=(\d+)', log)
    if args.profile: passed = passed and len(cpu_rows) == 2
    validation = dict(passed=bool(passed), exit=result.returncode, fixed=args.fixed, angular=args.angular, angular_profile=args.angular_profile, sigma_degrees=args.sigma_degrees, projection_geometry=geometry, shader_iterations=args.shader_iterations, draws=args.draws, legacy=args.legacy, audit_control=args.audit_control, timing=args.timing, baseline=args.baseline, timing_rows=timing_rows, cpu_rows=cpu_rows, dynamic=args.dynamic, samples=args.samples, depth=args.depth, gaze_loss=args.gaze_loss, negative=args.disable_read, fault=args.fault, old_failure=args.expect_old_failure, unsupported_runtime=args.expect_unsupported_runtime,
                      bindings=bindings, targets=targets, mapped_scene=mapped_scene, ordinary_output=ordinary_output, headset=False, benchmark=args.timing)
    (args.output / 'validation.json').write_text(json.dumps(validation, indent=2) + '\n')
    print(json.dumps(validation), flush=True)
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(client() if sys.argv[1:] == ['client'] else main())
