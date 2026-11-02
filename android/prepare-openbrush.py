#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
"""Verify a pinned public APK and decode the metadata required by Klepton.

Defaults to the Open Brush MVP pin; pass --pin for another pinned Unity app."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--apk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--pin', type=Path, default=Path(__file__).with_name('openbrush-mvp.json'))
    args = parser.parse_args()
    pin = json.loads(args.pin.read_text())
    apk, output = args.apk.resolve(), args.output.resolve()
    if output.exists():
        parser.error('Use a new output directory; existing assets will not be replaced.')
    digest = hashlib.sha256(apk.read_bytes()).hexdigest()
    if apk.stat().st_size != pin['bytes'] or digest != pin['sha256']:
        parser.error(f"APK does not match the pinned public {pin['asset']} release.")
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(['apktool', 'd', '-s', '-p', str(output.parent / 'apktool-framework'),
                    '-o', str(output), str(apk)], check=True)
    package = ET.parse(output / 'AndroidManifest.xml').getroot().get('package')
    if package != pin['package']:
        raise ValueError(f'Unexpected package {package}')
    boot = (output / 'assets/bin/Data/boot.config').read_text()
    if 'xrsdk-pre-init-library=UnityOpenXR' not in boot:
        raise ValueError('APK is not the expected Unity OpenXR build')
    libraries = sorted((output / 'lib/arm64-v8a').glob('*.so'))
    manifest = dict(apk=str(apk), pin=str(args.pin.resolve()), sha256=digest, package=package,
                    libraries={p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in libraries},
                    metadata={name: hashlib.sha256((output / name).read_bytes()).hexdigest()
                              for name in ['AndroidManifest.xml', 'apktool.yml', 'assets/bin/Data/boot.config']})
    (output / 'quest-preparation.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(json.dumps(manifest, indent=2))


if __name__ == '__main__':
    main()
