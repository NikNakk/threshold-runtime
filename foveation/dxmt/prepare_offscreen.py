#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Clone a private Wine runtime/prefix and overlay the paired DXMT test build."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--wine-source', required=True, type=Path)
    parser.add_argument('--prefix-source', required=True, type=Path)
    parser.add_argument('--dxmt-build', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--bridge-build', type=Path, help='Optional paired wineopenxr PE/Unix build')
    args = parser.parse_args()
    wine, prefix, build, output = (p.resolve() for p in (
        args.wine_source, args.prefix_source, args.dxmt_build, args.output))
    overlays = {
        'src/d3d11/d3d11.dll': 'lib/wine/x86_64-windows/d3d11.dll',
        'src/dxgi/dxgi.dll': 'lib/wine/x86_64-windows/dxgi.dll',
        'src/winemetal/winemetal.dll': 'lib/wine/x86_64-windows/winemetal.dll',
        'src/winemetal/unix/winemetal.so': 'lib/wine/x86_64-unix/winemetal.so',
    }
    sources = {destination: build / source for source, destination in overlays.items()}
    if args.bridge_build:
        for arch, name in [('x86_64-windows', 'wineopenxr.dll'), ('x86_64-unix', 'wineopenxr.so')]:
            sources[f'lib/wine/{arch}/{name}'] = args.bridge_build.resolve() / arch / name
    required = [wine / 'bin/wine', prefix / 'system.reg', *sources.values()]
    for path in required:
        if not path.is_file(): parser.error(f'Missing prerequisite: {path}')
    output.mkdir(parents=True, exist_ok=False)
    # APFS clone-on-write keeps the test independent without duplicating gigabytes.
    for source, name in [(wine, 'wine'), (prefix, 'prefix')]:
        subprocess.run(['/bin/cp', '-cR', str(source), str(output / name)], check=True)
    runtime = output / 'wine'
    for destination, source in sources.items():
        target = runtime / destination
        if not target.parent.resolve().is_relative_to(runtime):
            raise ValueError(f'Overlay parent is outside the cloned runtime: {target}')
        target.unlink(missing_ok=True)
        shutil.copy2(source, target)
        if destination.endswith('.dll'):
            # Wine may resolve an existing prefix builtin before a relocated
            # runtime. Keep the paired PE files explicit in this test prefix.
            pe = output / 'prefix/drive_c/windows/system32' / target.name
            if not pe.parent.resolve().is_relative_to(output / 'prefix'):
                raise ValueError(f'Prefix overlay parent escapes the clone: {pe}')
            pe.unlink(missing_ok=True)
            shutil.copy2(source, pe)
    (output / 'preparation.json').write_text(json.dumps(dict(
        wine_source=str(wine), prefix_source=str(prefix), dxmt_build=str(build),
        wine=str(runtime), prefix=str(output / 'prefix'), overlays={str(src): dst for dst, src in sources.items()}), indent=2) + '\n')
    print(output)


if __name__ == '__main__':
    main()
