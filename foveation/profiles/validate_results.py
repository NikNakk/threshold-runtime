#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Validate recorded Metal geometry and exact descriptor-integral arithmetic."""

import argparse
import json
import math
from pathlib import Path

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("inputs", nargs="+", type=Path)
a = p.parse_args()
for path in a.inputs:
    model = json.loads(path.read_text())
    keys = set()
    max_match_error = 0
    for row in model["rows"]:
        key = (row["layout"], row["profile"], tuple(row["gaze_degrees"]))
        assert key not in keys, key
        keys.add(key)
        w, h = row["width"], row["height"]
        exact = row["physical_width"] * row["physical_height"] / w / h
        assert abs(exact - row["physical_budget"]) < 1e-12
        integrals = []
        for name in ["horizontal_rates", "vertical_rates"]:
            values = row[name]
            assert len(values) >= 2
            assert all(math.isfinite(v) and 0 <= v <= 1 for v in values)
            integrals.append(
                (sum(values) - 0.5 * (values[0] + values[-1])) / (len(values) - 1)
            )
        assert abs(math.prod(integrals) - row["descriptor_budget"]) < 1e-6
        assert exact + 1e-5 >= row["descriptor_budget"]
        for name in ["decoded_x", "decoded_y"]:
            values = row[name]
            assert len(values) == 2049
            assert all(math.isfinite(v) for v in values)
            assert abs(values[0]) < 1e-5
            assert all(b >= x for x, b in zip(values, values[1:]))
        covered = row["decoded_x"][-1] * row["decoded_y"][-1] / w / h
        assert abs(covered - row["covered_budget"]) < 1e-10
        assert abs(covered - exact) < 1e-5
        if row["gaze_degrees"] == [0, 0] and row["profile"].startswith("gaussian"):
            max_match_error = max(max_match_error, abs(exact - row["match_target"]))
    assert keys
    print(
        f"PASS {path}: {len(keys)} maps; largest centred Gaussian match error {100*max_match_error:.4f} percentage points"
    )
