#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
# Check out the pinned Wine bridge Monado map-provider branch (foveation/integration.json).
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec python3 "$here/../sources.py" wine_xr ${TF_WINE_XR_SOURCE:+--source "$TF_WINE_XR_SOURCE"} \
  ${TF_WINE_XR_SOURCE_OUT:+--output "$TF_WINE_XR_SOURCE_OUT"}
