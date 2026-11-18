#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
# Run tests/zink_gles_probe.c (built by `make zink-probe`) against the Mesa Zink
# build from zink/build.sh over KosmicKrisp. The environment here is what a
# Klepton Zink backend has to set; see docs/android/zink-gles-backend.md.
#   QXR_ZINK_OUT   Mesa build directory (zink/build.sh's output)
#   QXR_KK_ICD     KosmicKrisp ICD manifest
#   QXR_GLES       GLES version to report (MESA_GLES_VERSION_OVERRIDE), default 3.2
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="${QXR_ZINK_OUT:-$HOME/Code/alyx-native/build/zink-gles-arm64}"
icd="${QXR_KK_ICD:-$HOME/Code/alyx-native/build/kk-integration/src/kosmickrisp/vulkan/kosmickrisp_mesa_devenv_icd.aarch64.json}"
gles="${QXR_GLES:-3.2}"
probe="${QXR_ZINK_PROBE:-$HOME/Code/alyx-native/build/quest-mvp/zink-gles-probe}"
[ -x "$probe" ] || { echo "no probe at $probe (make -C $here/.. zink-probe)" >&2; exit 1; }
case "$gles" in 3.2) glsl=320 ;; 3.1) glsl=310 ;; 3.0) glsl=300 ;; *) glsl= ;; esac
export DYLD_LIBRARY_PATH="$out/src/egl:$out/src/mesa/glapi/es2api:$out/src/gallium/targets/dri:/opt/homebrew/lib"
export VK_DRIVER_FILES="$icd" LIBGL_DRIVERS_PATH="$out/src/gallium/targets/dri"
export MESA_LOADER_DRIVER_OVERRIDE=zink MESA_KK_EXPERIMENTAL="${MESA_KK_EXPERIMENTAL-custom_border}"
export MESA_GLES_VERSION_OVERRIDE="$gles"
[ -z "$glsl" ] || export MESA_GLSL_VERSION_OVERRIDE="$glsl"
exec "$probe"
