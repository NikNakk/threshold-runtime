#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Check out the foveation integration sources pinned in integration.json.

Every component is a branch in its own repository. This clones the local
checkout (or the published repository when no local checkout exists), fetches
the pinned branch, verifies that the pinned commit is on it, and checks that
commit out on a local branch of the same name. No patches are applied.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
LOCK = Path(__file__).with_name('integration.json')


def git(path, *args, capture=False):
    command = ['git', '-C', str(path), *args]
    if capture:
        return subprocess.check_output(command, text=True).strip()
    subprocess.run(command, check=True)


def checkout(name, source, output):
    pin = json.loads(LOCK.read_text())['sources'][name]
    local = Path(os.path.expanduser(source or pin['local_source']))
    origin = str(local) if local.exists() else pin['repository']
    output = Path(output or ROOT / pin['output']).resolve()
    if output.exists():
        raise SystemExit(f'Refusing to overwrite {output}; choose another output directory')
    subprocess.run(['git', 'clone', '--shared' if local.exists() else '--no-tags', '--no-checkout', origin,
                    str(output)], check=True)
    git(output, 'fetch', '--quiet', origin, f'+refs/heads/{pin["branch"]}:refs/remotes/pinned/{pin["branch"]}')
    if subprocess.run(['git', '-C', str(output), 'merge-base', '--is-ancestor', pin['commit'],
                       f'pinned/{pin["branch"]}']).returncode:
        raise SystemExit(f'{name}: {pin["commit"]} is not on {pin["branch"]} in {origin}')
    git(output, 'switch', '--quiet', '-c', pin['branch'], pin['commit'])
    for path, url in pin.get('submodules', {}).items():
        git(output, 'config', f'submodule.{path}.url', url.replace('{source}', str(local)))
    if pin.get('submodules'):
        git(output, '-c', 'protocol.file.allow=always', 'submodule', 'update', '--init')
    if git(output, 'rev-parse', 'HEAD^{tree}', capture=True) != git(output, 'rev-parse', pin['commit'] + '^{tree}',
                                                                     capture=True):
        raise SystemExit(f'{name}: checkout does not match the pinned tree')
    print(f'{name}: {pin["branch"]} at {pin["commit"][:12]} in {output}')
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('component', choices=sorted(json.loads(LOCK.read_text())['sources']))
    parser.add_argument('--source', help='local checkout to clone from (default: the pin\'s local_source)')
    parser.add_argument('--output', help='directory to create (default: the pin\'s output)')
    args = parser.parse_args()
    checkout(args.component, args.source, args.output)


if __name__ == '__main__':
    main()
