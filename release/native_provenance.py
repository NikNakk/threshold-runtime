#!/usr/bin/env python3
"""Write machine-readable provenance for the native host build inputs."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open('rb') as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def sha256_tree(root):
    """Hash sorted, length-prefixed relative paths and fixed-size content digests."""
    root = Path(root)
    digest = hashlib.sha256()
    files = sorted(path for path in root.rglob('*') if path.is_file())
    if not files:
        raise ValueError(f'No patch inputs in {root}')
    for path in files:
        relative = path.relative_to(root).as_posix().encode('utf-8')
        digest.update(len(relative).to_bytes(8, 'big'))
        digest.update(relative)
        digest.update(bytes.fromhex(sha256_file(path)))
    return digest.hexdigest()


def head(path):
    return subprocess.check_output(
        ['git', '-C', str(path), 'rev-parse', 'HEAD'], text=True
    ).strip()


def create_provenance(klepton, klepton_source, openxr, openxr_source,
                      patch, patch_tree):
    inputs = {
        'klepton': {'source': klepton_source, 'commit': head(klepton)},
        'openxr': {'source': openxr_source, 'commit': head(openxr)},
    }
    if klepton_source == 'fetched':
        inputs['klepton']['patch_sha256'] = sha256_file(Path(patch))
        inputs['klepton']['patch_tree_sha256'] = sha256_tree(Path(patch_tree))
    return {'schema_version': 1, 'inputs': inputs}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--klepton', required=True)
    parser.add_argument('--klepton-source', required=True, choices=('fetched', 'explicit'))
    parser.add_argument('--openxr', required=True)
    parser.add_argument('--openxr-source', required=True, choices=('fetched', 'explicit'))
    parser.add_argument('--patch', required=True)
    parser.add_argument('--patch-tree', required=True)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()
    provenance = create_provenance(
        args.klepton, args.klepton_source, args.openxr, args.openxr_source,
        args.patch, args.patch_tree
    )
    Path(args.output).write_text(json.dumps(provenance, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
