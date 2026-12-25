#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""Install the Debian ARM64 libraries Half-Life: Alyx expects from a Linux system.

system-libraries.json pins every package and library by SHA-256. Packages are downloaded from
Debian or its archive, or taken from --from DIR when it already holds them. Only the listed libraries and the
packages' copyright files are kept.

  python3 linux/alyx/fetch_system_libraries.py [--from DIR] [--output DIR]
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import urllib.request

HERE = Path(__file__).resolve().parent
DEFAULT = Path.home() / 'Library/Application Support/Threshold XR/GuestLibraries/alyx'


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def download(package, target):
    """Debian's servers drop a version once a newer one is out; its archive keeps every one."""
    for url in (package['url'], package['archive']):
        try:
            with urllib.request.urlopen(url, timeout=60) as response, target.open('wb') as file:
                shutil.copyfileobj(response, file)
            if sha256(target) == package['sha256']:
                return
        except OSError as error:  # includes HTTP errors and timeouts
            problem = error
        else:
            problem = 'it is not the pinned file'
    raise ValueError(f'could not download {target.name}: {problem}')


def install(manifest, output, local=None):
    output = Path(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    available = {p.name: p for p in Path(local).rglob('*.deb')} if local else {}
    with tempfile.TemporaryDirectory(dir=output.parent, prefix='.libraries-') as temporary:
        work, ready = Path(temporary), Path(temporary) / 'ready'
        (ready / 'licenses').mkdir(parents=True)
        for package in manifest['packages']:
            name = package['url'].rsplit('/', 1)[1]
            deb = available.get(name)
            if not deb:
                deb = work / name
                download(package, deb)
            if sha256(deb) != package['sha256']:
                raise ValueError(f'{name} does not match its pinned checksum')
            tree = work / package['name']
            tree.mkdir()
            data = next(n for n in subprocess.check_output(['/usr/bin/tar', '-tf', str(deb)], text=True).split()
                        if n.startswith('data.tar'))
            archive = subprocess.Popen(['/usr/bin/tar', '-xOf', str(deb), data], stdout=subprocess.PIPE)
            subprocess.run(['/usr/bin/tar', '-xf', '-', '-C', str(tree)], stdin=archive.stdout, check=True)
            archive.stdout.close()
            if archive.wait():
                raise ValueError(f'cannot unpack {name}')
            for path in tree.rglob('*'):
                if path.is_file() and not path.is_symlink() and path.name in manifest['libraries']:
                    shutil.copyfile(path, ready / path.name)
            notice = tree / 'usr/share/doc' / package['name'] / 'copyright'
            if notice.is_file():
                shutil.copyfile(notice, ready / 'licenses' / f'{package["name"]}.txt')
        for name, digest in manifest['libraries'].items():
            if not (ready / name).is_file() or sha256(ready / name) != digest:
                raise ValueError(f'{name} is missing from the packages or differs from its pinned checksum')
        old = work / 'old'
        if output.exists():
            output.rename(old)
        ready.rename(output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--from', dest='local', type=Path, metavar='DIR', help='use .deb files already in this folder')
    parser.add_argument('--output', type=Path, default=DEFAULT)
    options = parser.parse_args()
    try:
        install(json.loads((HERE / 'system-libraries.json').read_text()), options.output, options.local)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f'{str(error)[:1].upper()}{str(error)[1:]}. Check the internet connection and try again.\n')
    print(f'Installed support libraries in {options.output}')
