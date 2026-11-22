#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Plot decoded Metal maps. These are density/storage predictions, not GPU speedups."""

import argparse, csv, json, math
from pathlib import Path
import numpy as np
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.colors import Normalize

ROOT = Path(__file__).resolve().parents[2]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--input", type=Path, required=True)
p.add_argument("--output", type=Path, required=True)
a = p.parse_args()
a.output.mkdir(parents=True, exist_ok=True)
data = json.loads(a.input.read_text())
rows = data["rows"]
NAMES = {
    "smoothstep": "Smoothstep 20–35°",
    "gaussian-clamped": "Clamped Gaussian",
    "gaussian-floor": "Gaussian with axis floor",
    "gaussian-core": "20° core + Gaussian tail",
    "fb-high-budget-blend": "FB HIGH shape, budget blend",
    "fb-high": "FB HIGH (Monado)",
    "fb-medium": "FB MEDIUM (Monado)",
    "fb-low": "FB LOW (Monado)",
    "fb-high-fixed-image-centre": "FB HIGH, fixed image centre",
}
COLORS = ["#1768ac", "#dc5d1c", "#22855b", "#8a52a3", "#ad3667", "#5c626b"]
PROFILES = [
    "smoothstep",
    "gaussian-clamped",
    "gaussian-floor",
    "gaussian-core",
    "fb-high-budget-blend",
]
NAMES["smoothstep"] = (
    f"Smoothstep {data['active_core_degrees']:g}–{data['active_edge_degrees']:g}°"
)
NAMES["gaussian-core"] = f"{data['active_core_degrees']:g}° core + Gaussian tail"
plt.rcParams.update(
    {
        "font.size": 10,
        "axes.spines.top": False,
        "axes.spines.right": False,
        "figure.facecolor": "white",
        "savefig.facecolor": "white",
    }
)


def get(profile, layout="separate-eye", gaze=(0, 0)):
    return next(
        r
        for r in rows
        if r["profile"] == profile
        and r["layout"] == layout
        and r["gaze_degrees"] == list(gaze)
    )


def axes(r):
    n = len(r["decoded_x"]) - 1
    u = np.linspace(0, 1, n + 1)
    # Midpoint derivatives of Metal's sampled coordinate decoder, in physical/logical pixels.
    rx = np.diff(r["decoded_x"]) / r["width"] * n
    ry = np.diff(r["decoded_y"]) / r["height"] * n
    return (u[:-1] + u[1:]) * 0.5, rx, ry


def density(r, tx, ty):
    v = r["views"][0]
    l, rt, up, d = np.tan(v["fov_radians"])
    rect = v["rect"]
    u = (rect[0] + (np.tan(np.radians(tx)) - l) / (rt - l) * rect[2]) / r["width"]
    vv = (rect[1] + (up - np.tan(np.radians(ty))) / (up - d) * rect[3]) / r["height"]
    f, rx, ry = axes(r)
    xx = np.interp(u, f, rx)
    yy = np.interp(vv, f, ry)
    return xx * yy, xx, yy


def eccentricity(tx, ty, yaw=0, pitch=0):
    x = np.tan(np.radians(tx))
    y = np.tan(np.radians(ty))
    gx = math.tan(math.radians(yaw))
    gy = math.tan(math.radians(pitch))
    cosine = (1 + x * gx + y * gy) / (
        np.sqrt(1 + x * x + y * y) * math.sqrt(1 + gx * gx + gy * gy)
    )
    return np.degrees(np.arccos(np.clip(cosine, -1, 1)))


base = get("smoothstep")
l, rt, up, d = np.degrees(base["views"][0]["fov_radians"])
tx = np.linspace(l, rt, 420)
ty = np.linspace(d, up, 420)
xx, yy = np.meshgrid(tx, ty)
e = eccentricity(xx, yy)
# Ideal radial reference: fit spherical-eccentricity Gaussian area density in uniform render pixels.
fov = np.tan(base["views"][0]["fov_radians"])
ux = (np.arange(768) + 0.5) / 768
vx = (np.arange(768) + 0.5) / 768
px = np.degrees(np.arctan(fov[0] + ux * (fov[1] - fov[0])))
py = np.degrees(np.arctan(fov[2] - vx * (fov[2] - fov[3])))
PX, PY = np.meshgrid(px, py)
E = eccentricity(PX, PY)
lo, hi = 0.25, 180
for _ in range(60):
    mid = (lo + hi) / 2
    b = np.mean(0.09 + 0.91 * np.exp(-0.5 * (E / mid) ** 2))
    if b < base["physical_budget"]:
        lo = mid
    else:
        hi = mid
ideal_sigma = (lo + hi) / 2

fig, axs = plt.subplots(2, 3, figsize=(15, 9), layout="constrained")
for ax, profile in zip(axs.flat, PROFILES + ["ideal-radial"]):
    if profile == "ideal-radial":
        z = 0.09 + 0.91 * np.exp(-0.5 * (e / ideal_sigma) ** 2)
        title = (
            "Ideal spherical radial reference\nNot representable by one separable map"
        )
    else:
        r = get(profile)
        z = density(r, xx, yy)[0]
        title = f"{NAMES[profile]}\n{r['physical_width']}×{r['physical_height']} · {100*r['physical_budget']:.2f}% physical pixels"
    im = ax.pcolormesh(
        tx, ty, z, vmin=0, vmax=1, cmap="magma", shading="auto", rasterized=True
    )
    cs = ax.contour(xx, yy, e, levels=[20, 35, 50], colors=["#b8d4da"], linewidths=0.6)
    for label in ax.clabel(cs, fmt="%d°", fontsize=8):
        label.set_color("#263238")
        label.set_bbox(dict(facecolor="white", edgecolor="none", alpha=0.8, pad=0.2))
    ax.set(
        title=title,
        xlabel="Horizontal projection angle (degrees)",
        ylabel="Vertical projection angle (degrees)",
        aspect="equal",
    )
fig.colorbar(
    im,
    ax=axs,
    shrink=0.8,
    label="Decoded area density: physical pixels / logical pixels",
)
fig.suptitle(
    f"Matched physical-pixel budgets · PSVR2 left-eye projection · {base['width']}×{base['height']} logical pixels"
)
fig.savefig(a.output / "density-maps.png", dpi=170)
fig.savefig(a.output / "density-maps.svg")
plt.close(fig)

fig, axs = plt.subplots(1, 2, figsize=(13, 4.7), layout="constrained")
radii = np.linspace(0, 42, 500)
diag = np.degrees(np.arctan(np.tan(np.radians(radii)) / math.sqrt(2)))
for profile, color in zip(PROFILES, COLORS):
    r = get(profile)
    axs[0].plot(
        radii,
        density(r, radii, np.zeros_like(radii))[0],
        color=color,
        label=NAMES[profile],
    )
    axs[1].plot(radii, density(r, diag, diag)[0], color=color, label=NAMES[profile])
for ax, title in zip(
    axs, ["Horizontal meridian", "45° azimuth on the gaze-centred sphere"]
):
    ax.plot(
        radii,
        0.09 + 0.91 * np.exp(-0.5 * (radii / ideal_sigma) ** 2),
        "k--",
        lw=1.3,
        label="Ideal spherical radial reference",
    )
    ax.set(
        xlabel="True spherical eccentricity (degrees)",
        ylabel="Decoded area density",
        ylim=(0, 1.06),
        title=title,
    )
    ax.grid(alpha=0.18)
fig.legend(
    *axs[1].get_legend_handles_labels(), fontsize=8, loc="outside lower center", ncol=3
)
fig.savefig(a.output / "density-cuts.png", dpi=170)
fig.savefig(a.output / "density-cuts.svg")
plt.close(fig)

profiles = [
    "smoothstep",
    "gaussian-clamped",
    "gaussian-floor",
    "gaussian-core",
    "fb-low",
    "fb-medium",
    "fb-high",
    "fb-high-budget-blend",
]
fig, ax = plt.subplots(figsize=(12, 5.8), layout="constrained")
ind = np.arange(len(profiles))
width = 0.24
for offset, key, label, color in [
    (-1, "descriptor_budget", "Descriptor integral", "#c6cdd4"),
    (0, "covered_budget", "Decoded covered extent", "#58a2be"),
    (1, "physical_budget", "Physical texture extent", "#1768ac"),
]:
    ax.barh(
        ind + offset * width,
        [get(p)[key] * 100 for p in profiles],
        height=width,
        color=color,
        label=label,
    )
ax.set_yticks(ind, [NAMES[p] for p in profiles])
ax.invert_yaxis()
ax.set(
    xlabel="Fraction of unfoveated render pixels (%)",
    title="A rate of 0.3 per axis is 0.09 area density; Metal also quantizes the map",
    xlim=(0, 50),
)
ax.legend(loc="lower right")
ax.grid(axis="x", alpha=0.15)
fig.savefig(a.output / "pixel-budgets.png", dpi=170)
fig.savefig(a.output / "pixel-budgets.svg")
plt.close(fig)

fig, axs = plt.subplots(1, 3, figsize=(15, 4.8), layout="constrained")
for ax, layout in zip(axs, ["separate-eye", "packed-stereo", "overlapping-eye-union"]):
    for profile, color in zip(PROFILES, COLORS):
        vals = [
            100 * get(profile, layout, g)["physical_budget"]
            for g in [(0, 0), (20, 0), (0, 16)]
        ]
        ax.plot(range(3), vals, "o-", label=NAMES[profile], color=color)
    ax.set_xticks(range(3), ["Centred", "Yaw +20°", "Pitch +16°"])
    ax.set(ylabel="Physical pixels / logical pixels (%)", title=layout)
    ax.grid(alpha=0.15)
axs[-1].legend(fontsize=8)
fig.suptitle(
    "Parameters matched at centred gaze, then held constant · no per-frame budget fitting"
)
fig.savefig(a.output / "layout-and-gaze.png", dpi=170)
plt.close(fig)

fig, axs = plt.subplots(1, 2, figsize=(10, 5), layout="constrained")
for ax, profile in zip(axs, ["fb-high-fixed-image-centre", "fb-high"]):
    r = get(profile)
    z = density(r, xx, yy)[0]
    im = ax.pcolormesh(
        tx, ty, z, vmin=0, vmax=1, cmap="magma", shading="auto", rasterized=True
    )
    ax.contour(xx, yy, e, levels=[20, 35], colors="#b8d4da", linewidths=0.6)
    ax.set(
        title=(
            "FB HIGH, gaze straight ahead" if profile == "fb-high" else NAMES[profile]
        ),
        xlabel="Horizontal projection angle (degrees)",
        ylabel="Vertical projection angle (degrees)",
        aspect="equal",
    )
fig.colorbar(im, ax=axs, shrink=0.8, label="Decoded area density")
fig.suptitle(
    "Same FB HIGH pixel budget; different centre semantics on asymmetric projection"
)
fig.savefig(a.output / "fb-centre-semantics.png", dpi=170)
plt.close(fig)

# Projected samples per degree on the horizontal/vertical meridians.
fig, axs = plt.subplots(1, 2, figsize=(13, 4.8), layout="constrained")
for axis, ax in enumerate(axs):
    theta = np.linspace(l if axis == 0 else d, rt if axis == 0 else up, 700)
    zeros = np.zeros_like(theta)
    tangent = np.tan(base["views"][0]["fov_radians"])
    span = tangent[1] - tangent[0] if axis == 0 else tangent[2] - tangent[3]
    pixels = base["views"][0]["rect"][2 + axis]
    jacobian = pixels / span * (1 + np.tan(np.radians(theta)) ** 2) * np.pi / 180
    ax.plot(theta, jacobian, "--", color="#888888", label="Unfoveated projection")
    for profile, color in zip(PROFILES, COLORS):
        rates = density(
            get(profile), theta if axis == 0 else zeros, zeros if axis == 0 else theta
        )[1 + axis]
        ax.plot(theta, rates * jacobian, color=color, label=NAMES[profile])
    ax.set(
        xlabel="Projection angle (degrees)",
        ylabel="Raster samples per degree",
        title="Horizontal meridian" if axis == 0 else "Vertical meridian",
    )
    ax.grid(alpha=0.15)
fig.legend(
    *axs[1].get_legend_handles_labels(), loc="outside lower center", ncol=3, fontsize=8
)
fig.suptitle(
    "Projection geometry matters: a constant peripheral rate is not constant samples per degree"
)
fig.savefig(a.output / "samples-per-degree.png", dpi=170)
plt.close(fig)

# Pixel-weighted annular statistics, using actual projection and decoded Metal density.
metrics = []
for r in rows:
    if r["gaze_degrees"] != [0, 0] or r["layout"] != "separate-eye":
        continue
    z, rx, ry = density(r, PX, PY)
    rings = []
    for lo, hi in [(0, 5), (5, 10), (10, 20), (20, 30), (30, 40), (40, 50), (50, 65)]:
        mask = (E >= lo) & (E < hi)
        values = z[mask]
        anis = np.maximum(rx, ry)[mask] / np.maximum(np.minimum(rx, ry)[mask], 1e-9)
        rings.append(
            {
                "degrees": [lo, hi],
                "mean_area_density": float(values.mean()),
                "p10_area_density": float(np.quantile(values, 0.1)),
                "p90_area_density": float(np.quantile(values, 0.9)),
                "mean_axis_anisotropy": float(anis.mean()),
            }
        )
    ideal = 0.09 + 0.91 * np.exp(-0.5 * (E / ideal_sigma) ** 2)
    thin = []
    for radius in [5, 15, 25, 35, 45, 55]:
        vals = z[(E >= radius - 0.5) & (E < radius + 0.5)]
        thin.append(
            {
                "degrees": radius,
                "mean_density": float(vals.mean()),
                "azimuth_cv": float(vals.std() / vals.mean()),
            }
        )
    metrics.append(
        {
            k: r[k]
            for k in [
                "profile",
                "layout",
                "sigma_degrees",
                "fb_blend",
                "physical_width",
                "physical_height",
                "physical_budget",
                "covered_budget",
                "descriptor_budget",
                "match_target",
            ]
        }
        | {
            "rings": rings,
            "thin_annuli": thin,
            "rmse_to_chosen_radial_reference": float(
                np.sqrt(np.mean((z - ideal) ** 2))
            ),
        }
    )
summary = {
    "method": "Density from finite differences of actual Metal coordinate decoding; full projection rectangle, no lens visibility mask. Budgets are pixel counts, not GPU time.",
    "device": data["device"],
    "ideal_radial_sigma_degrees": ideal_sigma,
    "rows": metrics,
}
(a.output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
with (a.output / "budgets.csv").open("w") as f:
    keys = [
        "layout",
        "profile",
        "gaze_degrees",
        "sigma_degrees",
        "fb_blend",
        "width",
        "height",
        "physical_width",
        "physical_height",
        "descriptor_budget",
        "covered_budget",
        "physical_budget",
        "match_target",
    ]
    w = csv.DictWriter(f, fieldnames=keys)
    w.writeheader()
    w.writerows({k: r[k] for k in keys} for r in rows)
print(a.output / "density-maps.png")
