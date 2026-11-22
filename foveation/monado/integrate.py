#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Compose the map-lookup changes with the local unified-buffer prerequisite."""
import argparse
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def git(source, *args):
    return subprocess.check_output(['git', '-C', str(source), *args], text=True).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=Path.home() / 'Code/monado-2')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/monado-foveation-composed')
    args = parser.parse_args()
    lock = json.loads((ROOT / 'foveation/integration.json').read_text())['monado']
    if args.output.exists():
        parser.error('Output already exists; choose a new source directory')
    git(args.source, 'cat-file', '-e', lock['full_stack_base'] + '^{commit}')
    subprocess.run(['git', 'clone', '--shared', str(args.source.resolve()), str(args.output.resolve())], check=True)
    subprocess.run(['git', '-C', str(args.output), 'checkout', '-b', 'integration/foveation-composed', lock['full_stack_base']], check=True)
    patch = ROOT / lock['patch']
    subprocess.run(['git', '-C', str(args.output), 'apply', '--check', str(patch)], check=True)
    subprocess.run(['git', '-C', str(args.output), 'apply', '--index', str(patch)], check=True)
    tree = git(args.output, 'write-tree')
    if tree != lock['full_stack_tree']:
        raise SystemExit('Composed source tree differs from the locked tested tree')
    print('Verified composed Monado tree:', tree)
    print('Changes are staged on the prerequisite base; no installed runtime was changed.')


if __name__ == '__main__':
    main()
