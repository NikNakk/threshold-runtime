#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Build a byte/timing parity check against the exact legacy DXMT helper."""
import argparse
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dxmt-source', type=Path, default=ROOT / 'build/dxmt-shared-foveation')
    parser.add_argument('--prefix', type=Path, default=ROOT / 'build/foveation-v0.1.0')
    parser.add_argument('--arch', choices=['arm64', 'x86_64'], default='arm64')
    args = parser.parse_args()
    code = (args.dxmt_source / 'src/winemetal/unix/winemetal_unix.c').read_text()
    start = code.index('static NTSTATUS\n_MTLDevice_rateMapInversePositions', code.index('#else'))
    end = code.index('\n#endif', start)
    out = ROOT / 'build/foveation-tests'
    out.mkdir(parents=True, exist_ok=True)
    include = out / 'legacy_coordinate_helper.inc'
    include.write_text(code[start:end].replace('_MTLDevice_rateMapInversePositions', 'legacy_positions'))
    command = ['clang', '-arch', args.arch, '-O2', '-Wall', '-Wextra', '-Werror',
               '-I' + str(args.prefix.resolve() / 'include'), '-DTF_LEGACY_HELPER_SOURCE="' + str(include) + '"',
               str(ROOT / 'foveation/tests/coordinate_parity_bench.m'),
               '-L' + str(args.prefix.resolve() / 'lib'), '-lthreshold_foveation',
               '-Wl,-rpath,' + str(args.prefix.resolve() / 'lib'), '-framework', 'Metal', '-framework', 'Foundation',
               '-o', str(out / ('coordinate-parity-' + args.arch))]
    subprocess.run(command, check=True)


if __name__ == '__main__':
    main()
