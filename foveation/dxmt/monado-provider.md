# Monado-owned maps for DXMT intermediates

`MWXR_FOVEATION_PROVIDER=monado-angular` with
`MWXR_GAZE_FOVEATION="0.3,12,27,2"` uses the additive MNDX v5 angular profile.
Monado now owns the legacy DXMT policy, gaze filtering and native map cache;
the bridge only passes scene extent, rectangles/FOVs and binds the returned
map. `MWXR_GAZE_FOVEATION_FIXED=1` preserves the legacy 20/35-degree fallback.
Cache hits perform no descriptor rate calculations. No per-frame FB swapchain
updates or diagnostic META queries are needed. The full FOV cache key corrects
the legacy omission of vertical FOVs. A missing v5 function fails explicitly.

An optional MNDX v6 shape chain supports `MWXR_ANGULAR_PROFILE=gaussian-clamped`,
`gaussian-floor` or `gaussian-core`, with `MWXR_ANGULAR_SIGMA_DEGREES`. No override
keeps the original smoothstep. Tracked gaze loss retains the original broad
fallback. See the [matched-budget PSVR2 study](../profiles/README.md) for fits,
limitations, visualisations and separate rendering timings. The standard FB
provider and shared helper ABI remain unchanged.

The ARM/Rosetta native tests compare exact 64+32 descriptor floats and sampled
Metal mapping coordinates against frozen legacy code, rather than comparing
angular maps with standard FB HIGH. This establishes equivalent map geometry;
it does not establish whole-game CPU/GPU performance parity.

The previous standard-policy control remains available as `MWXR_FOVEATION_PROVIDER=monado` with
`MWXR_GAZE_FOVEATION=1`. It applies a standard FB high/eye-tracked profile and
borrows the exact map from Monado, including for scene targets whose dimensions
differ from the final swapchain. `MWXR_GAZE_FOVEATION_FIXED=1` selects a fixed
standard profile for controls. Legacy angular-profile numeric settings do not
configure this provider: policy and invalid-gaze behaviour belong to Monado.
Use Monado's simulated eye input for synthetic gaze, rather than the bridge's
legacy synthetic-gaze setting.

This opt-in path requires `DXMT_RATE_MAP_POSITION=1`, `DXMT_RATE_MAP_READ=1` and
`DXMT_STAY_WARPED=external`. Incomplete settings are rejected: disabling the
read/layout integration also disables DXMT's exclusion of imported final
swapchain images. The new provider requires the additive experimental v4
`xrLookupFoveationMetalStateForExtentMNDX` entry point; a missing entry point is
an explicit error. It does not silently substitute the legacy angular provider.
The existing provider remains the default.

## Data and image ownership

The bridge's existing scene-size/copy-source detection supplies the target
extent and eye rectangles. Monado builds and caches immutable maps for those
rectangles and view indices. The cache key includes target dimensions, even
when the rectangles and revision match another lookup. Valid extents are
1..16384 per axis; this lookup allocates no swapchain images. Per-array-layer
lookup results have independent lifetimes from compositor selections.

The bridge retains a map snapshot before returning it across the Wine call.
DXMT retains the render selection and layout tables for recorded work, records
the layout of written intermediate contents, translates subsequent reads, and
reconstructs ordinary final swapchain images. The bridge never calls the
selecting Get query for this provider. Monado consequently samples the final
images ordinarily. Existing explicit application transport is not overridden;
combining it with this implicit provider is rejected. Vulkan FDM precedence is
unchanged.

For separate-eye alternating rendering, the bridge carries the actual next-eye
view indices as well as its existing rectangle selection. That route is not
covered by the packed-stereo fixture below. Depth/MSAA, arrays, native game
behaviour, gaze latency and performance remain separate validation work.

## Reproduce the candidate

All work is in isolated sources/builds. Nothing is installed or enabled in a
game profile. The Monado source is the pinned foveation branch
(`python3 foveation/sources.py monado`), which includes the lookup and the
opt-in simulated gaze on base `0a78d70db4346f4e32cbd61c60f92ff450b7f853`. Build both the arm64 service and x86_64 runtime with the FB,
META and MNDX foveation gates enabled. The existing GLES notes describe that
configuration; the tested builds are `build/monado-quest-gaze-build` and
`build/monado-scene-maps-x86_64`.

The Wine bridge source is the `integration/monado-rate-maps` branch of
`NikNakk/macos-wine-xr` (base `30bb848f29b9d822b9635a077db744efb5db2c20`):

```sh
foveation/dxmt/integrate_monado_provider.sh
DXMT_SOURCE_DIR="$PWD/build/dxmt-shared-foveation" \
MWXR_WINE_SDK="$HOME/Code/wine-crossover/runtime" \
MWXR_WINE_SOURCE="$HOME/Code/wine-crossover/sources/wine" \
MWXR_WINE_RUNTIME="$PWD/build/dxmt-pinned-test/wine" \
MWXR_NATIVE_LOADER="$HOME/Code/macOS-wine-xr/build-in-process/openxr-loader-x64/src/loader/libopenxr_loader.dylib" \
OPENXR_SOURCE_DIR="$HOME/Code/OpenXR-SDK" \
MWXR_IN_PROCESS_BUILD="$PWD/build/wine-xr-monado-maps-build" \
  build/wine-xr-monado-maps/scripts/build-in-process-gate.zsh
make -C foveation dxmt-monado-probe
python3 foveation/dxmt/prepare_offscreen.py \
  --wine-source build/dxmt-pinned-test/wine --prefix-source build/dxmt-pinned-test/prefix \
  --dxmt-build build/dxmt-shared-foveation-build \
  --bridge-build build/wine-xr-monado-maps-build --output build/dxmt-new-monado-test
python3 foveation/tests/run_dxmt_monado.py \
  --wine build/dxmt-new-monado-test/wine --prefix build/dxmt-new-monado-test/prefix \
  --runtime build/monado-scene-maps-x86_64/openxr_monado-dev.json \
  --build build/monado-quest-gaze-build --output runs/dxmt-new-monado-gaze
```

Use new output directories. `--fixed` runs the control; `--disable-read --fixed`
checks rejection of incomplete renderer settings. `--expect-unsupported-runtime
--fixed` with an older manifest checks missing-entry-point rejection.
The staging helper pairs the DXMT and optional OpenXR PE/Unix outputs and copies
PE files into the cloned prefix. The runner supplies an explicit builtin lookup
path, avoiding stale prefix DLLs or the relocated Wine binary's original path.

## Evidence

`runs/monado-scene-maps/validation.json` records the candidate hashes and checks.
The D3D11 fixture draws 25 scene passes at 768×384 per frame, allowing the real
scene-size report and 30-frame hysteresis to select that target. It samples that
intermediate into a 1024×512 packed-stereo swapchain and checks 30 final pixels
per frame. Two complete instance/session lifecycles each render 65 frames.
The acceptance gate requires mapped scene passes, ordinary output passes,
ordinary compositor bindings, scene-size selection, and changing map revisions
for the synthetic-gaze run. These are correctness checks, not benchmarks.

The earlier staging/shader failures and an unguarded disabled-read failure are
retained as investigation evidence. The final candidate rejects the incomplete
configuration before creating its native instance.

## Hardening follow-up

The [desktop consolidation notes](../desktop-validation.md) describe the
acquisition-safe failure fix, per-layer lifetime checks, source/ABI lock,
resolution and gaze-loss tests, end-to-end depth/MSAA coverage and timing mode.
The local integration commits are recorded in `../integration.json`.
Use the composed Monado source when also testing KK/GLES; the remote maintained
base by itself lacks the earlier unified-buffer prerequisite.
