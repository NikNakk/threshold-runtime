# Performance parity and ownership

Moving unchanged work between Monado, a helper library and a rendering backend
does not inherently require extra shading, copies or map computation. Performance
parity is a requirement to verify, not a cost accepted for maintainability.

The first ordinary/fixed/gaze timing comparison did **not** compare the old and
new implementations under identical work. It therefore did not establish a
consolidation regression. Foveation itself needs coordinate translation and
sometimes layout conversion; those costs can outweigh the savings for a trivial
gradient shader. They already exist in the legacy stay-warped implementation.

## Isolating the shared helper

`tests/build_coordinate_bench.py` extracts the actual legacy DXMT coordinate
helper and compiles it beside calls to the shared library. Both consume each of
128 identical Metal map objects, and their complete shader-table bytes must
match. Cold construction is measured in alternating order. Cached lookup tests
include retain/release and alternate blocks to reduce ordering bias.

On this Apple M5, the observed means were:

| Architecture | Legacy cold | Shared cold | Legacy cached | Shared cached |
| --- | ---: | ---: | ---: | ---: |
| arm64 | 50.6 µs | 50.8 µs | 28 ns | 66 ns |
| x86_64 / Rosetta | 66.7 µs | 64.7 µs | 48 ns | 100 ns |

The cold differences should not be interpreted as significant speed changes.
The cached x86_64 difference is about **0.05 µs per call**, and this helper is
used when binding a changed map, not per fragment. The tables are byte-identical.
The library submits no GPU work and introduces no image copies; the renderer's
shader/table format and reconstruction operations are preserved. This isolates
the helper extraction, not every aspect of provider migration.

Reproduce with:

```sh
python3 foveation/tests/build_coordinate_bench.py --arch arm64
python3 foveation/tests/build_coordinate_bench.py --arch x86_64
build/foveation-tests/coordinate-parity-arm64
arch -x86_64 build/foveation-tests/coordinate-parity-x86_64
```

## Avoidable work removed

Profiling the complete provider found work that could be removed without reducing
quality or changing the selected maps:

- A fixed profile was reapplied every acquire. It now applies once per swapchain;
  extent/rectangle lookup remains current. In four instance/session cycles,
  profile updates fell from 256 to four while lookup count stayed 256.
- Detailed META validity queries and map logging were executed in the normal
  provider path. They now require `MWXR_FOVEATION_TRACE=1`. Correctness tests
  enable tracing; timing/production mode does not query META just to log it.
- Unchanged map snapshots retain their existing ownership instead of replacing
  an identical reference each frame.
- A tracked Monado update fetched current view FOVs twice. Gaze resolution now
  reuses the first result, removing a duplicate service round trip.

The repeated desktop fixture observed median CPU-side acquisition time changing
from about 137 to 88 µs for fixed maps and 232 to 203 µs for gaze. These are
**elapsed wall times, including IPC waits**, not CPU execution time or CPU
utilization. They include more than table generation. Per-API instrumentation
confirmed the duplicate update/query work; measurements are indexed by
`runs/foveation-hardening/provider-parity.json` and `final-timing.json`.

The GPU timings varied between trials. The fixed-profile before/after tests use
the same profile, rectangles and shader path; the CPU optimizations add no GPU
operations. Small GPU-time differences in these runs are not evidence of either
a regression or a speedup. Only the last frame is read back in timing mode,
allowing the other frames to proceed without a per-frame readback barrier.

## Provider policy remains a separate comparison

Legacy DXMT builds an angular profile with its own quantization/hysteresis and
map cache. The new provider requests Monado's standard profile, whose grid and
policy differ. Comparing those blindly would mix a policy/quality change with
code consolidation. Full-provider parity requires an agreed identical profile,
gaze/update sequence and cache-reuse policy, then matched CPU/GPU measurements.
The original provider remains the default while this is unresolved.

The intended ownership remains: Monado samples gaze and resolves policy; immutable
maps/tables are cached and reused; backends consume them without repeated policy
work. Frame data can be shared or returned through existing frame operations
where that removes unnecessary queries without making gaze stale. Such changes
must preserve sampling time and image-layout ownership rather than shifting cost
or silently reducing quality.

## Equivalent angular policy moved into Monado

The optional `monado-angular` provider preserves the legacy angular policy,
64x32 descriptor, gaze filtering and cache capacity. Native ARM and Rosetta
comparisons now require byte-identical descriptor rates and exactly matching
sampled Metal coordinates against frozen legacy code. This removes the
standard-FB-HIGH versus angular-profile difference from consolidation testing.
The only deliberate cache behavior correction is using complete FOVs instead
of the old key that omitted vertical angles and rounded horizontal angles.

The new runtime path uses one borrowed-map lookup, no per-frame FB profile
update and no diagnostic META getter. Fixed cache hits need no gaze queries;
tracked hits still locate runtime gaze, but never regenerate map rates. DXMT's
GPU commands, shaders, layout machinery and shared helper ABI are unchanged.
Equivalent maps imply equivalent raster geometry, not a measured whole-game
performance guarantee. Representative equal-profile CPU/GPU timings and headset
acceptance remain necessary before promotion.

The equal-profile fixed ABBA smoke runs (60 post-warmup samples per run) report:

| Provider | Median acquire wall time, two runs | Median GPU timestamp interval, two runs |
| --- | --- | --- |
| Legacy angular bridge | 138.55 / 123.30 us | 649.65 / 597.06 us |
| Monado angular | 81.70 / 44.30 us | 216.75 / 191.52 us |

Both audited controls use a mapped 768x384 scene and ordinary 1024x512 final
pass, with final pixels validated. Native exact-map tests separately require
matching descriptor rates and sampled coordinates. The fixture shows no new
cost, but the large timestamp difference is diagnostic: elapsed GPU intervals
can include submission/scheduling gaps and do not isolate GPU compute. Acquire
wall time includes IPC waiting and does not measure CPU utilization. No game
performance gain is claimed. Raw records and stage counts are indexed by
`runs/foveation-angular-evidence/equal-timing.json`; production profiling/traces
are disabled for the timing runs and separate audit controls enable validation.

The [PSVR2 shape study](profiles/README.md) adds matched-budget Gaussian profiles,
actual Metal PLF/decoded-map comparisons and CPU cache/miss benchmarks. Its
optional fragment-work fixture reports GPU timestamps separately from predicted
pixel budgets; these timings must not be compared directly with the earlier
simple-gradient timings above. Equal pixel area does not establish equal GPU
time, and the study does not promote a new default.
