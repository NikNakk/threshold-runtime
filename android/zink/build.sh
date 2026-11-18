#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
# Build Mesa's libEGL/libGLESv2 with the Zink gallium driver for quest-host
# GLES over KosmicKrisp, from the kk-zink fork, into their own output directory.
# See docs/android/zink-gles-backend.md.
#
# Only EGL (surfaceless platform) and GLES are built; KosmicKrisp is a separate
# build (it needs LLVM for CLC) whose ICD is chosen at run time with
# VK_DRIVER_FILES. The fork must carry "egl/surfaceless: allow Zink on the
# device-less path without LIBGL_ALWAYS_SOFTWARE", or EGL cannot initialize
# without a DRM device.
#
# Needs Meson, Ninja, Homebrew bison (macOS's bison 2.3 cannot parse Mesa's
# grammars) and a Python >= 3.10 with mako and pyyaml (QXR_MESA_PYTHON_BIN:
# a directory put first on PATH).
set -e
src="${QXR_MESA_SRC:-$HOME/Code/alyx-native/workspace/kk-zink}"
out="${QXR_ZINK_OUT:-$HOME/Code/alyx-native/build/zink-gles-arm64}"
pybin="${QXR_MESA_PYTHON_BIN:-$HOME/Code/alyx-native/workspace/alyx-mesa-py314/bin}"
bison="${QXR_BISON_BIN:-/opt/homebrew/opt/bison/bin}"
[ -d "$src/src/gallium/drivers/zink" ] || { echo "no Mesa source at $src (set QXR_MESA_SRC)" >&2; exit 1; }
grep -q 'disp->Options.ForceSoftware || disp->Options.Zink' "$src/src/egl/drivers/dri2/platform_surfaceless.c" ||
    { echo "$src lacks the surfaceless Zink fallback; see the comment at the top of $0" >&2; exit 1; }
# Resolve Meson and Ninja before the Python directory goes first on PATH: a venv's
# own meson wrapper may carry a stale interpreter path.
meson="${MESON:-$(command -v meson)}"
ninja="${NINJA:-$(command -v ninja)}"
export PATH="$bison:$pybin:$PATH"
# Zink dlopens @rpath/libvulkan.1.dylib, which resolves against libgallium's own
# rpaths; give it the Vulkan loader's directory so a host process needs no DYLD_*.
vkdir="${QXR_VULKAN_LIB_DIR:-/opt/homebrew/lib}"
options="-Dplatforms=macos -Dgallium-drivers=zink -Dvulkan-drivers= -Degl=enabled -Dgles1=disabled
         -Dgles2=enabled -Dopengl=true -Dglx=disabled -Dgbm=disabled -Dllvm=disabled -Dbuildtype=release
         -Dc_link_args=-Wl,-rpath,$vkdir -Dcpp_link_args=-Wl,-rpath,$vkdir"
if [ -f "$out/build.ninja" ]; then
    # shellcheck disable=SC2086
    "$meson" configure "$out" $options
else
    # shellcheck disable=SC2086
    "$meson" setup "$out" "$src" $options
fi
"$ninja" -C "$out"
ls -l "$out/src/egl/libEGL.dylib" "$out/src/mesa/glapi/es2api/libGLESv2.dylib" \
      "$out/src/gallium/targets/dri/"libgallium-*.dylib
