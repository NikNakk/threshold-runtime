#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
# Consolidate the maintained DXMT rebase, six later layout fixes and shared helpers.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
base="${TF_DXMT_SOURCE:-$HOME/Code/dxmt}"
out="${TF_DXMT_SOURCE_OUT:-$root/build/dxmt-shared-foveation}"
if [ -e "$out" ]; then
    echo "Refusing to overwrite $out; choose a new TF_DXMT_SOURCE_OUT" >&2
    exit 1
fi
git clone --shared "$base" "$out"
git -C "$out" switch -c integration/shared-foveation fcaae6d53d0aaad6bc4dc0e6604511d200cac6e2
git -C "$out" config submodule.external/nvapi.url "$base/external/nvapi"
git -C "$out" config submodule.include/native/directx.url "$base/include/native/directx"
git -C "$out" -c protocol.file.allow=always submodule update --init
git -C "$out" cherry-pick 0482175 98ea692 0492ab1 585ce5c eea53ec 93fc562
git -C "$out" apply --check "$here/../patches/dxmt-shared-map-helpers.patch"
git -C "$out" apply "$here/../patches/dxmt-shared-map-helpers.patch"

git -C "$out" apply --check "$here/../patches/dxmt-monado-scene-sizes.patch"
git -C "$out" apply "$here/../patches/dxmt-monado-scene-sizes.patch"
printf 'Integrated DXMT source: %s\n' "$out"
