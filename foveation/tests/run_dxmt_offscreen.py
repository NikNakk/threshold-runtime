#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Run existing D3D11 fixtures against an isolated shared-library DXMT runtime."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--wine', required=True, type=Path)
    parser.add_argument('--prefix', required=True, type=Path)
    parser.add_argument('--fixtures', required=True, type=Path,
                        help='macOS-wine-xr/build-in-process fixture directory')
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--only', action='append', default=[], help='Run only named cases')
    args = parser.parse_args()
    wine, prefix, fixtures = (p.resolve() for p in (args.wine, args.prefix, args.fixtures))
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    system32 = prefix / 'drive_c/windows/system32'
    if not (prefix / 'system.reg').is_file() or not system32.is_dir():
        parser.error('Prepare an isolated Wine prefix before running this suite')
    helpers = [
        ('warp-read-probe', 'wine_foveation_probe.dll'),
        ('depth-foveation-probe', 'wine_depth_foveation_probe.dll'),
    ]
    for directory, name in helpers:
        target = system32 / name
        target.unlink(missing_ok=True)
        shutil.copy2(fixtures / directory / 'x86_64-windows' / name, target)
    # Prevent an inherited game foveation profile or DLL override changing the test.
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(('DXMT_', 'MWXR_', 'DYLD_')) and k != 'WINEDLLOVERRIDES'}
    env.update(WINEPREFIX=str(prefix), WINEARCH='win64', WINEDEBUG='-all',
               WINESERVER=str(wine / 'bin/wineserver'),
               DYLD_FALLBACK_LIBRARY_PATH=f'{wine}/lib/wine/x86_64-unix:{wine}/lib',
               MTL_DEBUG_LAYER='1', DXMT_RATE_MAP_POSITION='1', DXMT_RATE_MAP_READ='1')
    cases = [
        ('mapped', [], {}, True),
        ('unfoveated', ['--unfoveated'], {}, True),
        ('untranslated-negative', [], {'DXMT_RATE_MAP_READ': '0'}, False),
        ('two-maps', ['--two-maps'], {}, True),
        ('relayout', ['--relayout'], {'DXMT_STAY_WARPED': 'external'}, True),
        ('relayout-disabled-negative', ['--relayout'],
         {'DXMT_STAY_WARPED': 'external', 'DXMT_RATE_MAP_RELAYOUT': '0'}, False),
        ('partial-copy', ['--partial-copy'], {}, True),
        ('compute-write', ['--compute-write'], {}, True),
        ('late-read', ['--late-read'], {}, True),
        ('scissor', ['--scissor'], {}, True),
    ]
    names = {row[0] for row in cases} | {f'stay-warped-{s}x-rate{r}' for s, r in [(2, '1'), (2, '.5'), (4, '.5')]}
    if set(args.only) - names: parser.error('Unknown case in --only')
    rows = []
    for name, flags, extra, expected in cases:
        if args.only and name not in args.only: continue
        directory = fixtures / 'warp-read-probe'
        case_env = dict(env, WINEDLLPATH=f'{wine}/lib/wine:{directory}', **extra)
        command = [str(wine / 'bin/wine'), str(directory / 'dxmt_warp_read_probe.exe'), *flags]
        # One loader trace establishes that the actual shared dylib was used.
        if name == 'mapped': case_env['DYLD_PRINT_LIBRARIES'] = '1'
        result = subprocess.run(command, env=case_env, cwd=output, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90)
        text = result.stdout
        (output / f'{name}.log').write_text(text)
        passed = (result.returncode == 0 and re.search(r'^PASS ', text, re.M)) if expected else (
            result.returncode != 0 and 'WARP_READ ' in text and
            max([float(x) for x in re.findall(r'outer_max_px=([\d.]+)', text)] or [0]) > 100)
        if name == 'mapped': passed = passed and bool(re.search(r'libthreshold_foveation(?:\.[0-9]+)*\.dylib', text))
        passed = bool(passed) and 'failed assertion' not in text.lower()
        rows.append(dict(case=name, passed=passed, exit=result.returncode, expected_success=expected))
        print(f'{"PASS" if passed else "FAIL"} {name}: exit={result.returncode}', flush=True)
    for samples, rate in [(2, '1'), (2, '.5'), (4, '.5')]:
        directory = fixtures / 'depth-foveation-probe'
        name = f'stay-warped-{samples}x-rate{rate}'
        if args.only and name not in args.only: continue
        command = [str(wine / 'bin/wine'), str(directory / 'dxmt_depth_foveation_probe.exe'),
                   str(samples), '512', '--msaa-source', rate, '--stay-warped']
        result = subprocess.run(command, env=dict(env, WINEDLLPATH=f'{wine}/lib/wine:{directory}',
                                DXMT_RATE_MAP_ATTACHMENT_PROBE='1'), cwd=output,
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90)
        text = result.stdout
        (output / f'{name}.log').write_text(text)
        controls = re.findall(r'STAY_WARPED_CONTROL[^\n]+', text)
        passed = result.returncode == 0 and len(controls) == 2 and all(
            'center_bad=0' in line for line in controls) and re.search(r'^STAY_WARPED size', text, re.M)
        if rate == '1': passed = passed and all('final_bad=0' in line for line in controls)
        passed = bool(passed) and 'failed assertion' not in text.lower()
        rows.append(dict(case=name, passed=passed, exit=result.returncode))
        print(f'{"PASS" if passed else "FAIL"} {name}: exit={result.returncode}', flush=True)
    (output / 'validation.json').write_text(json.dumps(dict(
        passed=all(row['passed'] for row in rows), cases=rows,
        headset=False, benchmark=False, runtime=str(wine)), indent=2) + '\n')
    return 0 if all(row['passed'] for row in rows) else 1


if __name__ == '__main__':
    raise SystemExit(main())
