#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Extract the maintained PSVR2 projection geometry and build the Metal probe."""

import argparse, hashlib, json, re, subprocess, platform
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument(
    "--source", type=Path, default=ROOT / "build/monado-foveation-full-stack"
)
p.add_argument("--output", type=Path, default=ROOT / "build/foveation-profile-study")
p.add_argument("--arch", choices=["arm64", "x86_64"], default=platform.machine())
a = p.parse_args()
a.source = a.source.resolve()
a.output.mkdir(parents=True, exist_ok=True)
f = a.source / "src/xrt/drivers/psvr2/psvr2.c"
source = f.read_text()
angles = {}
for axis in ["left", "right", "up", "down"]:
    m = re.search(
        r"fovs\[0\]\.angle_" + axis + r"\s*=\s*(-?[\d.]+)f\s*\*\s*\(M_PI / 180.0f\)",
        source,
    )
    if not m:
        raise SystemExit("Cannot identify PSVR2 projection " + axis)
    angles[axis] = float(m[1])
left = [angles[x] for x in ["left", "right", "up", "down"]]
right = [-left[1], -left[0], left[2], left[3]]
for text in [
    "fovs[1].angle_left = -fovs[0].angle_right",
    "fovs[1].angle_right = -fovs[0].angle_left",
]:
    if text not in source:
        raise SystemExit("PSVR2 mirroring changed; inspect driver geometry")
(a.output / "psvr2_geometry.h").write_text(
    "#pragma once\n#include <math.h>\nstatic const float kFovs[2][4] = {\n"
    + ",\n".join(
        " {" + ",".join(f"{x}f*(M_PI/180.0f)" for x in view) + "}"
        for view in [left, right]
    )
    + "\n};\n"
)
metadata = {
    "source": str(f.relative_to(a.source)),
    "source_sha256": hashlib.sha256(f.read_bytes()).hexdigest(),
    "commit": subprocess.check_output(
        ["git", "-C", str(a.source), "rev-parse", "HEAD"], text=True
    ).strip(),
    "fov_degrees": [left, right],
    "display_pixels": [4000, 2040],
    "policy_sources": {
        str(path.relative_to(a.source)): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in [
            a.source / "src/xrt/auxiliary/foveation/u_foveation_angular.c",
            a.source / "src/xrt/auxiliary/foveation/u_foveation.c",
            a.source / "src/xrt/auxiliary/metal/m_metal_foveation.m",
        ]
    },
    "note": "Projection geometry from this driver, not measured per-headset lens/visibility calibration.",
}
(a.output / "geometry.json").write_text(json.dumps(metadata, indent=2) + "\n")
aux = a.source / "src/xrt/auxiliary"
subprocess.run(
    [
        "clang",
        "-arch",
        a.arch,
        "-O2",
        "-c",
        str(aux / "foveation/u_foveation.c"),
        "-I" + str(aux),
        "-I" + str(a.source / "src/xrt/include"),
        "-o",
        str(a.output / "standard.o"),
    ],
    check=True,
)
subprocess.run(
    [
        "clang",
        "-arch",
        a.arch,
        "-O2",
        "-c",
        str(aux / "foveation/u_foveation_angular.c"),
        "-I" + str(aux),
        "-o",
        str(a.output / "angular.o"),
    ],
    check=True,
)
subprocess.run(
    [
        "clang",
        "-arch",
        a.arch,
        "-O2",
        "-c",
        str(aux / "metal/m_metal_foveation.m"),
        "-I" + str(aux),
        "-I" + str(a.source / "src/xrt/include"),
        "-o",
        str(a.output / "metal.o"),
    ],
    check=True,
)
subprocess.run(
    [
        "clang++",
        "-arch",
        a.arch,
        "-std=c++17",
        "-O2",
        "-Wno-missing-field-initializers",
        "-I" + str(aux),
        "-I" + str(a.source / "src/xrt/include"),
        "-I" + str(a.output),
        str(Path(__file__).with_name("metal_profile_probe.mm")),
        str(a.output / "metal.o"),
        str(a.output / "standard.o"),
        str(a.output / "angular.o"),
        "-framework",
        "Metal",
        "-framework",
        "Foundation",
        "-o",
        str(a.output / "metal-profile-probe"),
    ],
    check=True,
)
print(a.output / "metal-profile-probe")

subprocess.run(
    [
        "clang",
        "-arch",
        a.arch,
        "-O2",
        "-c",
        str(aux / "metal/m_metal_foveation_angular.m"),
        "-I" + str(aux),
        "-o",
        str(a.output / "cache.o"),
    ],
    check=True,
)
subprocess.run(
    [
        "clang++",
        "-arch",
        a.arch,
        "-std=c++17",
        "-O2",
        "-I" + str(aux),
        "-I" + str(a.output),
        str(Path(__file__).with_name("cpu_profile_bench.mm")),
        str(a.output / "angular.o"),
        str(a.output / "cache.o"),
        "-framework",
        "Metal",
        "-framework",
        "Foundation",
        "-o",
        str(a.output / "cpu-profile-bench"),
    ],
    check=True,
)
