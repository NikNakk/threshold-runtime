#!/bin/sh
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
# Check out the pinned DXMT shared-foveation branch (foveation/integration.json).
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
exec python3 "$here/../sources.py" dxmt ${TF_DXMT_SOURCE:+--source "$TF_DXMT_SOURCE"} \
  ${TF_DXMT_SOURCE_OUT:+--output "$TF_DXMT_SOURCE_OUT"}
