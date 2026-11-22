#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
source=${TF_WINE_XR_SOURCE:-$HOME/Code/macOS-wine-xr}
out=${TF_WINE_XR_SOURCE_OUT:-$root/build/wine-xr-monado-maps}
base=30bb848f29b9d822b9635a077db744efb5db2c20
if [ -e "$out" ]; then
    echo "Refusing to overwrite $out" >&2
    exit 1
fi
git -C "$source" cat-file -e "$base^{commit}"
git clone --shared "$source" "$out"
git -C "$out" checkout -b integration/monado-rate-maps "$base"
git -C "$out" apply --check "$here/../patches/wine-xr-monado-map-provider.patch"
git -C "$out" apply "$here/../patches/wine-xr-monado-map-provider.patch"
printf 'Prepared Monado map provider: %s\n' "$out"
