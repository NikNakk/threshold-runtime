#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Build the exact shared-library revision pinned by the runtime integrations."""
import argparse
import hashlib
import json
from pathlib import Path
import platform
import subprocess

ROOT = Path(__file__).resolve().parent.parent


def run(command):
    subprocess.run([str(x) for x in command], check=True)


def git(source, *args):
    return subprocess.check_output(['git', '-C', str(source), *args], text=True).strip()


def main():
    lock = json.loads(Path(__file__).with_name('dependency.json').read_text())
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=ROOT.parent / 'threshold-foveation')
    parser.add_argument('--prefix', type=Path)
    parser.add_argument('--test', action='store_true')
    parser.add_argument('--arch', choices=['universal', 'arm64', 'x86_64'], default='universal')
    args = parser.parse_args()
    suffix = '' if args.arch == 'universal' else '-' + args.arch
    prefix = (args.prefix or ROOT / f'build/foveation-v{lock["version"]}{suffix}').resolve()
    cache = ROOT / 'build/dependencies' / ('threshold-foveation-' + lock['commit'][:12])
    cache.parent.mkdir(parents=True, exist_ok=True)
    if not cache.exists():
        source = str(args.source.resolve()) if args.source.exists() else lock['repository']
        run(['git', 'clone', '--no-hardlinks', '--branch', lock.get('ref') or lock['tag'], source, cache])
    run(['git', '-C', cache, 'checkout', '--quiet', '--detach', lock['commit']])
    if git(cache, 'rev-parse', 'HEAD') != lock['commit']:
        raise SystemExit('Dependency checkout does not match the locked commit')
    if git(cache, 'status', '--porcelain'):
        raise SystemExit('Dependency checkout has changes; refusing to build a modified pin')
    build = ROOT / 'build/dependencies' / (cache.name + '-build-' + args.arch)
    command = ['cmake', '-S', cache, '-B', build, '-G', 'Ninja',
               '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_INSTALL_PREFIX=' + str(prefix)]
    architectures = ['arm64', 'x86_64'] if args.arch == 'universal' else [args.arch]
    if platform.system() == 'Darwin':
        command.append('-DCMAKE_OSX_ARCHITECTURES=' + ';'.join(architectures))
    run(command)
    run(['cmake', '--build', build, '--parallel', '8'])
    if args.test:
        run(['ctest', '--test-dir', build, '--output-on-failure'])
    run(['cmake', '--install', build])
    library = prefix / 'lib' / ('libthreshold_foveation.1.dylib' if platform.system() == 'Darwin'
                              else 'libthreshold_foveation.so.1')
    files = [library, prefix / 'include/threshold_foveation.h']
    receipt = dict(lock, architectures=architectures, source=str(cache), build=str(build),
                   sha256={str(p.relative_to(prefix)): hashlib.sha256(p.read_bytes()).hexdigest() for p in files})
    (prefix / 'threshold-foveation.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print('Pinned shared foveation prefix:', prefix)


if __name__ == '__main__':
    main()
