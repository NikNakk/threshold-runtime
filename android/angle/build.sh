#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
# Build stock ANGLE libEGL/libGLESv2 dylibs for quest-host GLES from the
# existing Chromium checkout, into their own output directory. Chromium's
# sources are not modified. use_static_angle=false yields the real unsuffixed
# libraries (Chromium otherwise names them *_test and leaves stubs).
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
cd "$src"
gn gen "$out" --args="$args"
autoninja -C "$out" third_party/angle:libEGL third_party/angle:libGLESv2
ls -l "$out/libEGL.dylib" "$out/libGLESv2.dylib"
