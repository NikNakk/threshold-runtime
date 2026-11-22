# PSVR2 angular foveation profile study

The most promising experiment is **clamped Gaussian** at a matched physical-pixel
budget. It gives a more circular density distribution while retaining more
10–30° density than the additive-floor Gaussian. It is a quality-distribution
trade, not a demonstrated performance improvement. Keep the existing smoothstep
default. The core-plus-Gaussian variant retains the broad protected centre but
changes little at the same budget, so it has no compelling advantage yet.

Three alternative shapes are implemented as opt-in Monado/DXMT profiles. The
existing default, shared library v0.1.0/ABI 1, driver shaders/layout rules,
stay-warped rendering, and explicit FDM precedence are preserved. No installed
runtime, game profile or headset setting was changed. Results below use the
Apple M5 desktop Metal device; no headset perceptual testing was performed.

The geometry is extracted from the maintained PSVR2 driver rather than a
symmetric 90° approximation: left eye −61.5°/+43.5° horizontally and ±53°
vertically, mirrored for the right eye. The driver display is 4000×2040;
2000×2040 per eye is the 100% reference, and 2800×2856 is the 140% render-size
example. This is the projection actually supplied by our driver, not a
per-headset measurement of lens visibility or distortion calibration. Hidden
lens regions are not masked in this study; budgets cover the entire render
rectangle. Apps can submit other extents/FOVs and need their own calibration.

Metal permits independent horizontal/vertical piecewise-linear sampling rates,
so the local area density is `D(x,y) = rx(x) * ry(y)`. A 0.3 rate in both axes is
0.09 area density; a full-rate axis crossed with a peripheral axis is 0.3, not
0.09. This creates the familiar cross-shaped tails. A zero-floor Gaussian
product is radial in a flat angular chart, but independent axis floors and the
wide perspective-to-sphere mapping prevent an exactly radial spherical field.
An arbitrary radial map generally is not rank one, so increasing the zone count
alone cannot remove this separability constraint. [Apple's rate-map documentation](https://developer.apple.com/documentation/metal/creating-a-rasterization-rate-map)
also states that actual sampling quality may exceed the requested samples.

The comparison uses the production angular recipe (64×32, or 32 horizontal
samples per eye in a packed stereo target), production Monado FB policy/map
builder (16×16 over the whole target), and actual Metal map creation. The raw
files store every descriptor sample, physical width/height, and 2049 decoded
positions on each axis. Density plots differentiate those decoded coordinates;
they do not simply colour the requested samples.

Metal's samples are PLF endpoints, so the theoretical descriptor integral is a
trapezoidal integral of each axis, multiplied together. The original control
has a 33.131% PLF budget versus 35.438% actual physical pixels. A simple mean of
sample values gives 32.387%; that rough estimate is retained separately in raw
records, not used as the exact descriptor integral or for matching. The legacy
recipe samples angles at zone midpoints while Metal interprets endpoints; that
existing convention is deliberately preserved. The measured decoder includes
both that convention and hardware compilation/rounding.

All Gaussian widths below were fitted **offline** against the control's actual
Metal physical area at centred gaze, holding the per-axis peripheral floor at
0.3. The runtime does not search for a budget each frame. Gaussian matches in the separate-eye table are
within 0.005 percentage points; the discontinuous FB diagnostic gets within
0.15 percentage points. Sigma is a per-axis linear-rate width, not an acuity
threshold or the radius of a full-rate region.

| Profile | Sigma | Metal physical extent per eye | Physical pixel budget |
| --- | ---: | ---: | ---: |
| Existing smoothstep 20–35° | — | 1640×1728 | 35.438% |
| Clamped Gaussian | 28.863° | 1640×1728 | 35.438% |
| Gaussian with axis floor | 20.898° | 1636×1732 | 35.434% |
| 20° core + Gaussian tail | 8.264° | 1640×1728 | 35.438% |
| Monado FB LOW | — | 1808×1840 | 41.601% |
| Monado FB MEDIUM | — | 1591×1626 | 32.350% |
| Monado FB HIGH (gaze-centred) | — | 1376×1404 | 24.158% |
| FB HIGH shape, diagnostic budget blend | — | 1664×1696 | 35.291% |

The three rates, using absolute angular displacement `d`, are:

- `gaussian-clamped`: `max(p, exp(-0.5*(d/sigma)^2))`.
- `gaussian-floor`: `p + (1-p)*exp(-0.5*(d/sigma)^2)`.
- `gaussian-core`: `max(p, exp(-0.5*(max(d-core,0)/sigma)^2))`.

The original smoothstep remains full-rate inside the active core and reaches
`p` at the outer edge. All alternatives use the existing gaze quantization,
hysteresis, 30-lookup hold, cache and retained map ownership. **Tracked gaze loss
returns to the original broad 20–35° smoothstep** after the hold; fixed-mode
comparisons use the selected shape. A successful fixed-map lookup does not
acquire gaze or evaluate a new recipe. New arithmetic only runs on a map miss.

![Decoded density at matched physical budgets](results/density-maps.png)

![Axis and diagonal density cuts](results/density-cuts.png)

The radial reference in these figures is an explicitly chosen spherical
Gaussian *area-density* field with a 0.09 floor, fitted to the same total
budget. It is an analysis reference, not a validated visual-acuity model and
not a realizable single Metal map. Its RMSE is not a perceptual quality score.
The statistics below weight logical render pixels in angular annuli; the CV
uses a thin 34.5–35.5° spherical annulus entirely inside this projection.

| Profile | Mean density at 10–20° | Mean density at 20–30° | Azimuthal density CV near 35° |
| --- | ---: | ---: | ---: |
| Existing smoothstep 20–35° | 1.000 | 0.916 | 25.4% |
| Clamped Gaussian | 0.908 | 0.726 | 3.8% |
| Gaussian with axis floor | 0.876 | 0.673 | 6.4% |
| 20° core + Gaussian tail | 1.000 | 0.922 | 28.5% |

The current profile overspends on diagonals near the square full-rate region
and changes density sharply between angular rings. Clamped Gaussian reduces
the azimuthal variation around 35° from about 25% to 4%, but lowers mean density
in the 10–20° region from 1.0 to about 0.91. Metal rounding still leaves a small
full-rate centre. It deserves high-contrast text, foliage, thin geometry,
rotation and saccade tests before promotion; the smaller protected centre may
be less tolerant of gaze error/latency than the original 20° core.

The additive-floor Gaussian is slightly closer to this chosen radial reference
in overall pixel-weighted error, but gives up more 10–30° density and spends more
on distant peripheral regions, including potentially invisible lens corners.
It is a useful second candidate, not automatically a better perceptual choice.
The 20° core variant preserves the original centre and nearly overlays the
smoothstep cuts. It is a conservative comparison, not a clear improvement.

The projection also changes the baseline number of logical pixels per degree.
Along the gaze meridians its Jacobian grows as `sec(angle)^2`. Consequently a
constant peripheral rate can produce a rise in raster samples per degree at
the far edge, even while its image-area density is constant. The chart below
shows that directly. It covers projection sampling, not the headset's visible
lens region or a retinal-acuity measurement. Matching an angular area-density
curve is therefore different from matching a desired samples-per-degree curve.

![Projected raster samples per degree](results/samples-per-degree.png)

Density alone does not determine perceived quality: the same area density can
have different X/Y anisotropy, texture filtering, aliasing, contrast and temporal
behaviour. [Patney et al.'s perceptual foveation research](https://research.nvidia.com/publication/2016-07_perceptually-based-foveated-virtual-reality)
reports peripheral contrast loss and temporal artefacts from some reduction
methods. We add no contrast enhancement, temporal filtering, blur or shader
changes here; none of the predicted quality trade-offs is headset-validated.

The registered FB API requests runtime/HMD-generated policies, not a prescribed
Gaussian curve. [Khronos's extension text](https://raw.githubusercontent.com/KhronosGroup/OpenXR-Docs/main/specification/sources/chapters/extensions/fb/fb_foveation_configuration.adoc)
is the basis for that distinction. The FB numbers here are specifically our
Monado implementation: three rate bands on a 16×16 grid, with LOW/MEDIUM/HIGH
peripheral rates 0.45/0.35/0.25. They are not universal Quest/FB density maps.
The standard HIGH profile uses fewer pixels than the original angular control,
so a direct speed/quality comparison would mix policy and budget.
`fb-high-budget-blend` increases its rates toward 1.0 to compare its shape at a
similar budget; it is an analysis-only diagnostic, not a new registered level.
Packed FB maps have only eight horizontal grid intervals per eye, affecting
centres and widths compared with separate-eye maps.

The fixed FB centre is NDC/image centre. On these asymmetric projections that
is around ±24°, whereas angular zero is straight ahead. Gaze-centred FB uses
the projected runtime gaze and the 16-zone quantization. The comparison below
holds HIGH's budget constant and changes only the centre semantics. This study
does not change the standard implementation.

![FB fixed versus gaze-centred geometry](results/fb-centre-semantics.png)

The existing tracked angular default is **12–27°**, not the fixed/fallback
20–35°. At 2800×2856 its separate-eye Metal budget is about 25.88%; the matched
clamped-Gaussian sigma is about 20.74° rather than 28.86°. Packed tracked values
are about 25.84% and 20.96°. Do not reuse a fixed-profile sigma while claiming
a matched tracked budget. [Tracked density figures](results/tracked-density-maps.png)
and raw `metal-tracked-140.json` are provided separately.

Layout can matter more than the choice between matched curves. The original
profile is 35.44% with a genuinely eye-specific map or packed stereo target,
but 49.10% when one overlapping rectangle conservatively unions both asymmetric
eye FOVs. Correct eye-specific selection would remove roughly 28% of those
physical pixels, where the renderer can safely identify the eye/pass; it cannot
be substituted blindly for a target used by both eyes. No driver routing change
is included. Parameters fitted at centred gaze are then held constant for yaw
+20° and pitch +16° (on the existing 2° grid); budgets drift with projection,
clipping, layout and Metal rounding.

![Layout and gaze sensitivity](results/layout-and-gaze.png)

These are **pixel budgets**, not GPU-time savings. The baseline uses 64.56%
fewer physical pixels than the unfoveated 140% render target, but geometry,
CPU submission, fixed pass costs, texture reads, reconstruction and compositor
work do not necessarily scale with that count. Equal physical area also does
not ensure equal tiling, memory efficiency or GPU time.

CPU microbenchmarks separately measure recipe construction, cold native-map
lookup/build, and cached lookup. They encode no GPU commands and contain no
IPC waits. One run on each architecture is shown; cold-map timings include
Metal allocation/compilation and are noisy.

| Profile | ARM recipe preparation | Rosetta recipe preparation | ARM / Rosetta cached lookup |
| --- | ---: | ---: | ---: |
| smoothstep | 1.182 µs | 3.481 µs | 171 / 256 ns |
| gaussian-clamped | 1.481 µs | 4.062 µs | 166 / 262 ns |
| gaussian-floor | 1.479 µs | 4.031 µs | 163 / 263 ns |
| gaussian-core | 1.476 µs | 4.072 µs | 163 / 261 ns |

The Gaussian math costs a fraction of a microsecond more **per recipe miss**;
cache hits evaluate neither trigonometry nor exponentials. Cold map build time
is tens of microseconds and does not establish a reliable shape ranking. This
is not a zero-compute-cost claim, and runtime acquisition wall time also
includes gaze/IPC work not represented by this microbenchmark.

The rendering benchmark uses a cloned Wine prefix, unchanged DXMT map/layout
integration, PSVR2 render FOVs, a 768×384 scene and ordinary 1024×512 final image.
This smaller scene has different Metal granularity: the control uses 508×256
physical pixels (44.10%). Gaussian sigmas are refitted for that extent, with
budgets within 0.18 percentage points. The shader optionally runs 128 dependent
ALU iterations across 25 repeated draws; default zero iterations keeps the
original gradient shader. Both session lifecycles validate final pixels.
Two forward/reverse interleaved runs per profile retain 60 post-warmup samples
each; per-run medians, not pooled pseudo-independent confidence intervals, are
shown. Final profiles do not change this rendering shader.

| Profile | Scene physical pixel budget | Measured GPU timestamp medians, two runs |
| --- | ---: | ---: |
| unfoveated | 100.00% | 2.070 ms / 2.066 ms |
| smoothstep | 44.10% | 1.299 ms / 1.307 ms |
| gaussian-clamped | 44.26% | 1.312 ms / 1.336 ms |
| gaussian-floor | 44.10% | 0.999 ms / 1.292 ms |
| gaussian-core | 43.92% | 1.328 ms / 1.332 ms |
| fb-high-fixed | 30.99% | 1.121 ms / 1.093 ms |

At this heavier workload, matched smoothstep and clamped Gaussian take about
1.30 versus 1.31–1.34 ms: there is no demonstrated GPU performance win from the
new curve, and a small difference remains in these samples. The floor variant
has a faster first run that does not repeat, so it is not evidence of an
intrinsic advantage. Standard fixed HIGH has a smaller, differently centred
budget and is not an equal-work control. A lighter 16-iteration dataset is also
retained; some results vary greatly, reinforcing the need for caution.

These are measured GPU timestamp **intervals**, which can include submission,
queue/interleaving and scheduling gaps, not an isolated count of GPU arithmetic.
Acquisition wall time is not CPU utilization. The fixture is not a representative
game and these numbers do not predict headset frame-time or image quality.
Native map dimensions and density predictions remain distinct from timings.

The full 17-check desktop suite passed with the selected clamped Gaussian,
including nested DXMT regressions, depth/MSAA, resize/loss/retry, GLES and
conflicting explicit FDM. The final change preserving legacy loss fallback was
then checked with all three alternative shapes through resize and repeated
simulated gaze loss/recovery. Native/Rosetta legacy map parity still passes
90,944 assertions per Metal test, portable policy tests pass 1,157 assertions,
and the real-runtime v6 API probe validates configuration, caching and lifetimes.
Hardware acceptance and representative game timings remain outstanding.

To select an alternative in the experimental bridge/runtime build:

```sh
export MWXR_FOVEATION_PROVIDER=monado-angular
export MWXR_GAZE_FOVEATION='0.3,12,27,2'
export MWXR_ANGULAR_PROFILE=gaussian-clamped
export MWXR_ANGULAR_SIGMA_DEGREES=28.862548828125
export MWXR_GAZE_FOVEATION_FIXED=1
export DXMT_RATE_MAP_POSITION=1
export DXMT_RATE_MAP_READ=1
export DXMT_STAY_WARPED=external
```

That sigma is the matched **fixed** 140% example. Use the fit for the actual
device, extent, layout and active profile. `gaussian-floor` and `gaussian-core`
select the other shapes. No profile override retains smoothstep. Explicitly
selecting a Gaussian without sigma uses 15°, which is valid but not necessarily
matched. Unknown names and invalid sigmas fail explicitly. The additive MNDX v6
shape chain preserves existing v5 struct/lookup ABI; older clients/defaults do
not need to pass it. These selectors affect the Monado angular path; they do
not silently reconfigure GL/GLES/Vulkan applications using standard FB or FDM.

The source locks and reproducible patches are in [integration.json](../integration.json).
The [provider integration](../dxmt/monado-provider.md) describes the complete
build/source composition. Reproduce this analysis with:

```sh
python3.12 -m venv build/profile-venv
build/profile-venv/bin/pip install -r foveation/profiles/requirements.txt
python3 foveation/profiles/build_probe.py
mkdir -p runs/my-profile-study
build/foveation-profile-study/metal-profile-probe 2800 2856 "$PWD/runs/my-profile-study/maps.json"
MPLCONFIGDIR="$PWD/build/profile-mpl-cache" build/profile-venv/bin/python \
  foveation/profiles/analyse.py --input runs/my-profile-study/maps.json --output runs/my-profile-study
```

Append `12 27` to the probe command for the valid-gaze profile; use `2000 2040`
for native-size geometry. `cpu-profile-bench maps.json output.json` measures
policy/cache cost. `build_probe.py --arch x86_64 --output build/foveation-profile-study-x64`
builds the Rosetta probes. Actual Metal execution needs a rate-map-capable GPU;
unsupported devices return 77 rather than producing a fake pass.

For the rendering benchmark, first create a native map dataset at `384 384`,
then use `benchmark.py --help` with a prepared cloned Wine prefix/runtime and
matching Monado service/client builds. It accepts `--shader-iterations`, `--draws`
and `--repeats`, interleaves profiles, records its model input and writes raw
per-run validations. `run_dxmt_monado.py` also accepts `--angular-profile`,
`--sigma-degrees` and `--projection-geometry geometry.json` for individual
correctness or timing runs. Projection overrides and fragment-work loops are
test-fixture features, not changes to application rendering.

The [curated results](results/) contain durable figures, CSV budgets, density
statistics and CPU/GPU summaries. All raw geometry, requested/decoded maps,
individual runs and validation receipts are indexed under
`runs/foveation-profile-study/validation.json`. Timing runs precede the final
tracked-loss-only fix; their fixed-mode recipes and decoded maps are verified
unchanged against the final probe. The 32.39% rough descriptor estimate in
preserved timing input snapshots is superseded by the main study's exact
33.13% PLF calculation; physical budgets/timing inputs are unaffected.

## User-operated headset comparison

Use the Windows **D3D11/DXMT** route for these profiles. The native Linux Alyx
FDM route and Quest GLES route are separate paths and do not consume these
selectors. The candidate Monado service, matching x86 client and new bridge
must be selected together; setting Gaussian variables on the installed runtime
alone is insufficient.

`headset_test.py` starts a temporary candidate service with its own socket and
Mach service, copies the installed service's environment settings (including
refresh rate, presenter, compositor and camera settings), and runs a Windows
Steam app against a prepared private Wine/prefix clone. It removes its temporary
service when the game exits. It does not unload or replace the installed
LaunchAgent. Only argument/preflight/dry-run checks have been performed for this
launcher; physical headset runs are user-operated.

1. Connect the PSVR2 normally. Quit running XR/Wine games and Windows Steam.
   Start and sign into **macOS Steam**. Close Threshold or other launchers that
   might restart the installed service. Clone the game prefix once from this
   checkout (the output must not already exist):

   ```sh
   cd /Users/nickkennedy/Code/threshold-runtime
   python3 foveation/dxmt/prepare_offscreen.py \
     --wine-source build/dxmt-profile-test/wine \
     --prefix-source "$HOME/Windows/prefix" \
     --dxmt-build build/dxmt-shared-foveation-build \
     --bridge-build build/wine-xr-profile-build \
     --output build/headset-foveation-test
   ```

   This stages the tested renderer and bridge into a private prefix. Game
   launchers still run ordinary installed game content and may use normal Steam
   saves/cloud behaviour; this is not a sandbox for game data.

2. Unload the ordinary service for the test session, so only the candidate can
   claim the headset USB interface:

   ```sh
   launchctl bootout "gui/$(id -u)" \
     "$HOME/Library/LaunchAgents/org.freedesktop.monado.service.plist"
   ```

   If already unloaded, do not treat that as a failed headset test. The launcher
   refuses to start while another `monado-service` process is running.

3. Verify the plan without starting hardware. The example uses installed Audio
   Trip (`826540`); replace the app ID with a familiar Windows D3D11 title:

   ```sh
   python3 foveation/profiles/headset_test.py --case off --appid 826540 \
     --output runs/headset-off --dry-run
   ```

   Then repeat without `--dry-run`. Verify the physical headset image, tracking,
   controllers and baseline geometry before judging foveation. A failure here
   is a candidate-stack baseline failure, not evidence about Gaussian quality.

4. Close the game between cases and use a new output folder each time:

   ```sh
   python3 foveation/profiles/headset_test.py --case fixed --appid 826540 \
     --output runs/headset-fixed --audit-start-frame 2400
   python3 foveation/profiles/headset_test.py --case fixed-core --appid 826540 \
     --output runs/headset-fixed-core --quiet
   python3 foveation/profiles/headset_test.py --case fixed-gaussian --appid 826540 \
     --output runs/headset-fixed-gaussian --quiet
   ```

   `fixed` is the existing 20–35° smoothstep, `fixed-core` retains a 20° core
   with a Gaussian tail, and `fixed-gaussian` is clamped Gaussian. Check the
   first run's `game/game.log` for `Monado angular map provider active`, the
   expected `angular shape=...`, and a mapped scene pass (`LAYOUT ... mapped=1`).
   Final output should remain ordinary (`mapped=0`). The three audited frames
   start at DXMT frame 2400; choose a later frame if they catch a loading screen.
   Map activation alone does not prove the actual scene is being foveated.

5. With a stable baseline, repeat using `--case gaze`, `gaze-core` and
   `gaze-gaussian`, each in a fresh process/output folder. Start the first gaze
   run without `--quiet`: the log must show `gaze=runtime valid=1` with changing
   map revisions as the eyes move. `valid=0` is expected for fixed mode, but a
   persistently invalid gaze run is testing the fallback rather than gaze
   foveation. Blink and return to the scene; there should be no persistent blur
   or incorrect placement. The normal 30-lookup hold and broad smoothstep loss
   fallback remain active.

The supplied sigmas are starting points from the **packed PSVR2 140%** fits:

| Case | Sigma | Protected core |
| --- | ---: | --- |
| `fixed` | — | Existing 20° |
| `fixed-core` | 8.303° | 20° |
| `fixed-gaussian` | 28.863° | Gaussian, no explicit flat core |
| `gaze` | — | Existing 12° with valid/held gaze |
| `gaze-core` | 8.412° | 12° with valid/held gaze |
| `gaze-gaussian` | 20.963° | Gaussian, no explicit flat core |
| `fixed-floor` | 20.881° | Additive-floor Gaussian, fixed centre |
| `gaze-floor` | 14.907° | Additive-floor Gaussian, tracked centre |

Optional `--case fb-fixed` and `fb-gaze` exercise the standard Monado FB HIGH
provider as controls. They use a different pixel budget; fixed FB centres on
the image rather than angular zero. Do not treat a speed/quality difference
against these controls as an equal-budget comparison.

Use `--sigma NUMBER` to select another width. Actual game target extent/FOV and
layout may differ, particularly overlapping per-eye maps. These starting values
are not a claim of matched budgets in an arbitrary game. Record target and
physical dimensions from the activation log; calibrate that actual configuration
before drawing an equal-budget GPU-performance conclusion.

For visual comparisons, use the same scene, render scale, AA and graphics
settings, disable adaptive/dynamic resolution if available, and let shaders and
loading settle. Look at small text, railings, high-contrast edges and foliage.
Compare a stationary head first, then eye-only target changes, then gentle head
turns both while maintaining world fixation and while looking head-forward.
Record blur, shimmering, obvious density transitions and brief foveal quality
loss after motion. Use `--quiet` after verifying activation to avoid map-trace
logging in the comparative runs.

To test stale frames/ATW, keep **headset refresh fixed** and use the game's
working application-frame limiter. The inspected installed settings use 90 Hz:
try stable application delivery near 90, then 45, then 30 FPS. If testing at
120 Hz instead, use 120/60/40. Confirm actual application cadence and that the
compositor keeps presenting at headset refresh. Do not lower headset refresh
as a substitute for dropping application FPS. If there is no reliable limiter,
record the observed frame ages/cadence rather than claiming a controlled cap.
Repeat the same motion sequence for smoothstep and each alternative. A wider
core is expected to be more tolerant of stale frames; ATW cannot reconstruct
missing detail. Updating the next map cannot repair an image already reused.
The script does not itself inject dropped frames or change the frame limiter.

For each run send the case/output folder, scene, app ID, fixed graphics/render
resolution, target/physical sizes, app FPS, headset refresh and observations.
`manifest.json` records the selected settings; `service.log`, service CSVs,
`launcher.log` and `game/game.log` carry diagnostics. Closing the game normally
stops the temporary service; Ctrl-C terminates the test app and cleans it up.
A zero game exit code is not a visual acceptance result. If the application
owns explicit FDM or the provider reports an unsupported combination, preserve
that path and use another compatible app for this comparison.

After all test games have closed, restore the ordinary service registration:

```sh
launchctl bootstrap "gui/$(id -u)" \
  "$HOME/Library/LaunchAgents/org.freedesktop.monado.service.plist"
```
