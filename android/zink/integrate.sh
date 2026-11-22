#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
# Combine the current KK integration with the GLES interop series in a new clone.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
workspace="${THRESHOLD_WORKSPACE:-$HOME/Code/alyx-native}"
out="${QXR_MESA_INTEGRATION:-$root/build/mesa-quest-gles}"
base="${QXR_KK_SOURCE:-$workspace/workspace/kk-integration-20261115}"
zink="${QXR_ZINK_SOURCE:-$workspace/workspace/kk-zink}"
if [ -e "$out" ]; then
    echo "Refusing to overwrite $out; choose a new QXR_MESA_INTEGRATION" >&2
    exit 1
fi
git clone --shared "$base" "$out"
git -C "$out" checkout -b integration/quest-gles-foveation 0def217279c
git -C "$out" fetch "$zink" claude/zink-kosmickrisp
git -C "$out" cherry-pick b598022b 6512fad4 7dd363ca daaf36e8 415b90ac 92a75c67
git -C "$out" apply --check "$here/patches/monado-metal-rate-maps.patch"
git -C "$out" apply "$here/patches/monado-metal-rate-maps.patch"
printf 'Integrated Mesa source: %s\n' "$out"
