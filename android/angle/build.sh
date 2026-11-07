#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
# Build patched ANGLE libEGL/libGLESv2 dylibs for quest-host GLES from the
# existing Chromium checkout, into their own output directory, after applying
# this directory's *.patch files to ANGLE (each skipped once already applied):
#   msl-zero-to-one-depth-invert.patch  glDepthRangef(near > far) with
#     glClipControlEXT(..., ZERO_TO_ONE) clipped every primitive on Metal
#     (SourceVR's reverse-Z water draws vanished).
#   metal-inverted-depth-viewport.patch  a glViewport or framebuffer change
#     while near > far left Metal's depth range unswapped, so depth was
#     inverted twice (distant SourceVR water drew in front of near geometry).
#   metal-srgb-controls.patch  native framebuffer sRGB write control and
#     texture/sampler decode control, including mipmaps and MSAA resolves.
# use_static_angle=false yields the real unsuffixed libraries (Chromium
# otherwise names them *_test and leaves stubs).
#
# With Xcode 26+ the Metal compiler is a separate component. When it is
# installed (xcodebuild -downloadComponent MetalToolchain) pass
# QXR_ANGLE_SYSTEM_METAL=1; otherwise this directory's hash-checked replay of
# an earlier compile of the same shader source is used.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
src="${CHROMIUM_SRC:-$HOME/Code/chromium/src}"
out="${QXR_ANGLE_OUT:-out/angle-quest-host}"
args='is_debug=false is_component_build=false target_cpu="arm64" symbol_level=1 use_remoteexec=false use_static_angle=false'
[ "${QXR_ANGLE_SYSTEM_METAL:-0}" = 1 ] || args="$args angle_metal_toolchain_dir=\"$here\""
export PATH="${DEPOT_TOOLS:-$HOME/Code/depot_tools}:$PATH" DEPOT_TOOLS_UPDATE=0
for patch in "$here"/*.patch; do
    [ -e "$patch" ] || continue
    if git -C "$src/third_party/angle" apply --reverse --check "$patch" 2>/dev/null; then continue; fi
    git -C "$src/third_party/angle" apply "$patch"
done
cd "$src"
gn gen "$out" --args="$args"
autoninja -C "$out" third_party/angle:libEGL third_party/angle:libGLESv2
ls -l "$out/libEGL.dylib" "$out/libGLESv2.dylib"
