#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Interleave matched-profile DXMT timing runs; report measured time separately from pixel budgets."""

import hashlib
import argparse, json, statistics, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
p = argparse.ArgumentParser(description=__doc__)
for name in [
    "wine",
    "prefix",
    "runtime",
    "build",
    "source",
    "geometry",
    "maps",
    "output",
]:
    p.add_argument("--" + name, type=Path, required=True)
p.add_argument("--repeats", type=int, default=2)
p.add_argument("--shader-iterations", type=int, default=16)
p.add_argument("--draws", type=int, default=25)
a = p.parse_args()
if not 1 <= a.repeats <= 10:
    p.error("repeats must be 1..10")
a.output.mkdir(parents=True, exist_ok=False)
model_bytes = a.maps.read_bytes()
model = json.loads(model_bytes)
(a.output / "model-input.json").write_bytes(model_bytes)
model_sha = hashlib.sha256(model_bytes).hexdigest()
geometry_bytes = a.geometry.read_bytes()
(a.output / "geometry-input.json").write_bytes(geometry_bytes)
geometry_sha = hashlib.sha256(geometry_bytes).hexdigest()
cases = [
    "unfoveated",
    "smoothstep",
    "gaussian-clamped",
    "gaussian-floor",
    "gaussian-core",
    "fb-high-fixed",
]
rows = []
common = [
    sys.executable,
    str(ROOT / "foveation/tests/run_dxmt_monado.py"),
    "--fixed",
    "--timing",
    "--profile",
    "--projection-geometry",
    str((a.output / "geometry-input.json").resolve()),
    "--shader-iterations",
    str(a.shader_iterations),
    "--draws",
    str(a.draws),
]
for key in ["wine", "prefix", "runtime", "build", "source"]:
    common += ["--" + key, str(getattr(a, key).resolve())]
for repeat in range(a.repeats):
    for case in (cases if repeat % 2 == 0 else list(reversed(cases))):
        name = f"{repeat}-{case}"
        out = a.output / name
        flags = []
        expected = 1.0
        physical = None
        if case == "unfoveated":
            flags = ["--baseline"]
        else:
            key = "fb-high-fixed-image-centre" if case == "fb-high-fixed" else case
            prediction = next(
                r
                for r in model["rows"]
                if r["layout"] == "packed-stereo"
                and r["gaze_degrees"] == [0, 0]
                and r["profile"] == key
            )
            expected = prediction["physical_budget"]
            physical = [prediction["physical_width"], prediction["physical_height"]]
            if case != "fb-high-fixed":
                flags = ["--angular", "--angular-profile", case]
                if case != "smoothstep":
                    flags += ["--sigma-degrees", str(prediction["sigma_degrees"])]
        command = common + flags + ["--output", str(out)]
        with (a.output / (name + ".log")).open("w") as log:
            result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT)
        validation = (
            json.loads((out / "validation.json").read_text())
            if (out / "validation.json").exists()
            else {}
        )
        samples = [
            (float(g), float(c))
            for frame, g, c in validation.get("timing_rows", [])
            if int(frame) >= 35
        ]
        row = {
            "case": case,
            "repeat": repeat,
            "passed": result.returncode == 0 and validation.get("passed", False),
            "predicted_physical_pixel_fraction": expected,
            "predicted_physical_extent": physical,
            "samples": len(samples),
            "output": str(out),
            "command": command,
        }
        if samples:
            row.update(
                median_gpu_timestamp_us=statistics.median(s[0] for s in samples),
                median_acquire_wall_us=statistics.median(s[1] for s in samples),
            )
        rows.append(row)
        report = {
            "passed": all(r["passed"] for r in rows),
            "complete": len(rows) == len(cases) * a.repeats,
            "headset": False,
            "rows": rows,
            "maps": str(a.maps.resolve()),
            "maps_snapshot": "model-input.json",
            "maps_sha256": model_sha,
            "geometry_snapshot": "geometry-input.json",
            "geometry_sha256": geometry_sha,
            "shader_iterations": a.shader_iterations,
            "draws": a.draws,
            "interpretation": "Physical pixel fractions are predictions at the scene extent. GPU timestamps are measured elapsed intervals, including potential queue/submission gaps. Acquire time includes IPC waits; it is not CPU utilization. Synthetic scene only.",
        }
        (a.output / "validation.json").write_text(json.dumps(report, indent=2) + "\n")
        print(
            json.dumps(
                {
                    k: row[k]
                    for k in [
                        "case",
                        "repeat",
                        "passed",
                        "predicted_physical_pixel_fraction",
                        "samples",
                        "median_gpu_timestamp_us",
                        "median_acquire_wall_us",
                    ]
                    if k in row
                }
            ),
            flush=True,
        )
        if not row["passed"]:
            raise SystemExit(1)
