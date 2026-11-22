#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
# Check out the pinned KosmicKrisp GLES/foveation branch (foveation/integration.json).
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
exec python3 "$here/../../foveation/sources.py" mesa ${QXR_KK_SOURCE:+--source "$QXR_KK_SOURCE"} \
  ${QXR_MESA_INTEGRATION:+--output "$QXR_MESA_INTEGRATION"}
