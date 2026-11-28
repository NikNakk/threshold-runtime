# Foveation integrations

The shared implementation lives in the private standalone repository
[`NikNakk/threshold-foveation`](https://github.com/NikNakk/threshold-foveation).
This directory contains dependency locking, driver adapters and integration tests.
[`dependency.json`](dependency.json) pins release 0.4.0 (tag `v0.4.0` at
`12a9f733b01a`, C ABI 1, API level 4; every level is additive, so drivers built
against 0.1 or 0.2 run unchanged on it). The local source checkout
is `../threshold-foveation`; builds use an independent, verified clean checkout
under `build/dependencies/`. No source is copied into the driver trees.

Integration sources are branches in their own repositories, pinned in
[`integration.json`](integration.json); no patches are carried here.
`python3 foveation/sources.py COMPONENT [--output DIR]` checks a
pinned commit out from the local repository (or the fork on GitHub), verifies it
is on its branch, and refuses to overwrite an existing directory:

| Component | Branch | Commit |
| --- | --- | --- |
| `monado` | `NikNakk/monado` `integration/foveation-image-maps` | `75033ab3460c` |
| `dxmt` | `NikNakk/dxmt` `integration/shared-foveation` | `3f03b52234ac` |
| `wine_xr` (former bridge) | `NikNakk/macos-wine-xr` `integration/monado-rate-maps` | `d59b7615b87c` |
| `threshold_wine_xr` (NotProton bridge) | `NikNakk/threshold-wine-xr` `monado-rate-maps` | `6d9cb7c3bfe8` |
| `mesa` (Quest GLES) | `NikNakk/mesa` `integration/kk-shared-foveation` | `83c465e00a85` |
| `kosmickrisp` (desktop, NotProton) | `NikNakk/mesa` `integration/kk-implicit-runtime-profiles` | `4ea862540cd3` |

NotProton's foveation (DXMT, Vulkan through KosmicKrisp, OpenGL through Zink)
builds from `monado`, `dxmt`, `threshold_wine_xr` and `kosmickrisp`. Monado's
pin publishes rate maps and per-view profiles on Metal swapchain images
(MNDX_foveation_metal version 7) and a two-eye process profile, on top of the
shared profile mathematics (`integration/foveation-shared-profiles`) and the
former full-stack tree (`integration/foveation-full-stack`, `f2b8c8733`). The
DXMT, former bridge and Quest GLES trees are identical to the ones the former
patches produced. The
older single-commit lookup and simulated-gaze patches are preserved as
`archive/foveation-metal-map-lookup-patch` and `archive/simulated-eye-gaze-patch`.

This is the first consolidation step for GLES/Zink/KosmicKrisp and DXMT. It is
an experimental versioned C ABI, not a replacement renderer. KosmicKrisp's
external-map path and DXMT native map helpers consume it now. DXMT also has an opt-in Monado map provider for intermediate targets; see
[the provider integration](dxmt/monado-provider.md). The [DXMT integration and offscreen checks](dxmt/README.md)
record the next consolidation milestone.

The [PSVR2 profile study](profiles/README.md) adds selectable Gaussian alternatives
inside Monado while keeping the smoothstep default. It compares decoded Metal
density maps at matched physical-pixel budgets, with separate CPU/GPU evidence.

## Division of responsibility

| Shared library | Rendering backend |
| --- | --- |
| Source precedence: explicit FDM, runtime map, optional implicit policy | Application API validation and FDM feature/offset semantics |
| Map dimensions and layer validation | Choosing which passes and intermediate images can be foveated |
| Retained bindings on Metal root textures, visible through texture views | Command recording, hazards, queue ordering and descriptor lifetime |
| Cached inverse, forward and integer-load coordinate tables | Shader rewriting and driver-specific parameter encodings |
| A common process-local Metal object ABI | Executing warp, unwarp, resolve, copy and layout-conversion operations |

Gaze acquisition and standard FB/META policy stay in Monado for the new runtime
path. The optional MNDX v5 angular provider also moves legacy DXMT policy and
cache ownership into Monado while preserving its map recipe; the shared library
stays at v0.1.0/ABI 1. Application-owned explicit FDM remains application-owned. Legacy implicit
profiles remain separate until migrated; a shared helper must not silently turn
an explicit application pass into a gaze-policy pass.

The library neither submits GPU work nor introduces image copies. Its Metal
objects are process-local; a buffer/map pointer cannot cross process boundaries.
Cross-process rate recipes continue to use Monado's existing transport.

## Explicit FDM is authoritative

The [native Quest and Alyx validation](native-validation.md) records the opt-in
packages and launch commands for these two paths.

`tf_select_source` chooses by the **presence** of an explicit FDM declaration,
not by whether the driver produced a reduced-rate map. Full-rate explicit
fallback must suppress the runtime/implicit map too. The integrated KK path also
recognizes carried explicit density state used by split/custom-resolve passes.

The consolidation fixes the earlier external-map fallback in `kk_fdm.c`, which
used `!map` and could substitute a runtime map after an explicit pass fell back
to full rate. Density uploads, application offsets, subsampled image/sampler
semantics and their shader lowering remain in KosmicKrisp.

## Lifetime and coordinate contract

`tf_metal_set_texture_map` retains the selected map on the root Metal texture.
A view sees the same binding. A failed replacement preserves the old binding;
NULL clears it. `tf_metal_copy_texture_map` returns a separately retained
snapshot that stays valid when another frame selects a new map. These bindings
are render selections, not a sufficient record of the layout of already-written
image contents. Metal's encoded render descriptor and the driver's parameter
references retain the resources needed by submitted work.

Maps are immutable. Coordinate tables are cached per map object and array layer;
a profile revision alone is **not** a layout identity. Neither equal dimensions
nor equal revision numbers prove that two images use the same mapping.
Coordinates are Metal texture coordinates. Flip/packed-view policy is resolved
by the provider (Monado for the new GLES route), rather than applied again here.

`tf_metal_copy_coordinate_buffer` uses the existing DXMT float-buffer layout:

1. Four floats: physical width, physical height, logical width, logical height.
2. Inverse X and Y at physical pixel centres.
3. Forward X and Y at logical pixel boundaries, including the final boundary.
4. Integer-load X and Y at logical pixel centres, clamped to physical texels.

DXMT's native inverse-position helper now uses this adapter without changing
its current shader layout. KK currently uses Metal's native parameter
buffer with its own header; that driver format is intentionally retained.

## Extending stay-warped rendering

The useful common rule is that **each image carries the layout it was written
with**, independently of the newest gaze selection. Each backend must enforce:

- A load/blend under a different map requires relayout before the pass starts.
- Sampling and integer loads use the source image's recorded mapping.
- A raw copy preserves layout only when both sides have a compatible identical
  mapping; otherwise a backend must convert/reconstruct or decline the operation.
- MSAA colour, depth, stencil and resolves must have compatible coverage and
  mapping. A map on the final swapchain alone does not foveate engine work.
- The final image is either ordinary, or paired with the exact map used to render
  it. Reconstruction in both the backend and compositor would be incorrect.

Those GPU transformations belong in DXMT and KK: one records D3D11 work and
rewrites DXBC/LLVM/AIR; the other records Vulkan work and rewrites NIR/MSL. Their
render-pass, descriptor and synchronization models cannot be replaced by this
small C library. A shared description of image layouts/conversions can follow
once both adapters exercise the same contract; a common shader compiler is not
required.

Monado v3 `xrGetFoveationMetalStateMNDX` also selects the map for the next
released image. The Monado foveation branch adds the experimental v4
`xrLookupFoveationMetalStateMNDX`, which borrows a map without selecting it for
compositor reconstruction. Cache tests cover selection independence and retained
map lifetimes. An isolated service probe also passes public v4 discovery, packed
and single-view lookup, invalid-rectangle rejection and legacy Get compatibility. It is on the Monado branches above and in [PR #10](https://github.com/NikNakk/monado/pull/10).
The extent lookup also accepts intermediate target dimensions, and the
opt-in Wine bridge provider now uses it for DXMT. Fixed and moving-gaze
packed-stereo fixtures pass with scene-size detection and ordinary final images.

## Build and checks

```sh
make -C foveation all
make -C foveation check
make -C foveation ARCH=x86_64 OUT=../build/foveation-x86_64 check
```

The Metal implementation/combined dylib is LGPL-2.1-or-later because coordinate
table construction is adapted from the experimental DXMT path; see `NOTICE` and
the standalone repository's `COPYING.LIB`. The C header/source-selection code
is MIT. Driver adapters retain their original licensing; the DXMT adapter's
LGPL text is in `dxmt/COPYING.LIB`.

The default universal install is `build/foveation-v0.1.0`, with `include/`,
`lib/`, a versioned dylib, CMake/pkg-config metadata and a build receipt.
Both arm64 KK and x86_64 DXMT use this same prefix. The standalone repository
provides Linux/macOS CI; local GPU tests cover the Metal implementation.

Enable shared bindings in the combined Mesa checkout:

```sh
/opt/homebrew/bin/meson configure build/mesa-quest-gles-kk \
  -Dthreshold-foveation-root="$PWD/build/foveation-v0.1.0"
# Use the same Python/LLVM/bison PATH as the original Mesa build.
/opt/homebrew/bin/ninja -C build/mesa-quest-gles-kk -j8
make -C android OUT="$PWD/build/quest-foveation" \
  MESA_SRC="$PWD/build/mesa-quest-gles" ZINK_OUT="$PWD/build/mesa-quest-gles-zink" \
  zink-shared-foveation-probe
KK_METAL_FOVEATION=1 KK_FDM_DEBUG=1 \
  QXR_ZINK_PROBE="$PWD/build/quest-foveation/zink-shared-foveation-probe" \
  QXR_ZINK_OUT="$PWD/build/mesa-quest-gles-zink" \
  QXR_KK_ICD="$PWD/build/mesa-quest-gles-kk/src/kosmickrisp/vulkan/kosmickrisp_mesa_devenv_icd.aarch64.json" \
  android/zink/probe.sh
```

The shared probe binds a map directly through the library in its executable;
the separately loaded KK driver retrieves it through the same dylib. A build
using the old private registry fails its gradient test, so this checks actual
cross-module integration, not just matching API signatures. Leaving the Mesa
option empty retains the standalone prototype without this dependency.

The explicit conflict probe wraps the existing workspace FDM test source and
requires its shader fixtures (override `FDM_PROBE_SOURCE` if needed):

```sh
make -C foveation explicit-fdm-precedence
VK_DRIVER_FILES="$PWD/build/mesa-quest-gles-kk/src/kosmickrisp/vulkan/kosmickrisp_mesa_devenv_icd.aarch64.json" \
  MESA_KK_EXPERIMENTAL=fdm KK_METAL_FOVEATION=1 \
  build/foveation-tests/explicit-fdm-precedence "$HOME/Code/alyx-native/kk-tests/fdm" --subsampled
```

Recorded checks are in `runs/foveation-consolidation/validation.json`:

- Native Metal tests pass on arm64 and x86_64/Rosetta: layered coordinate tables,
  invalid selections, texture views, retained old-frame snapshots and precedence.
- Shared-registry GLES gradient: two asymmetric maps and disabling foveation pass.
- Explicit two-eye rate-mapped FDM with texelFetch: correct pixels, 33.7% of
  full-rate fragment invocations.
- Explicit signed per-eye offsets, two passes and repeated submission pass.
- An external map bound to an explicit full-rate target does not override it.
  Restoring the old fallback guard makes this test fail at command-buffer end;
  the fixed source was restored and rebuilt afterwards.
- Moving-gaze GLES compositor: 80 rendered frames and 80 exact stereo interior
  samples pass (`runs/quest-gles-shared-foveation/validation.json`).

No DXMT game, desktop GL game, performance benchmark or physical headset run was
performed for this consolidation milestone. Defaults and installed runtimes
remain unchanged.

## DXMT adoption follow-up

The maintained DXMT rebase plus six recovered image-layout fixes now builds with
this library and passes 13 offscreen cases. See [the integration recipe and
results](dxmt/README.md). This adds D3D11 renderer validation to the earlier
library-only x86_64 tests. The next opt-in provider step is documented
[here](dxmt/monado-provider.md); no installed game profile is enabled.

## Monado lookup candidate

The lookup and simulated eye gaze are both on the pinned Monado branch
(`python3 foveation/sources.py monado`); fixed maps do not need synthetic gaze. The installed runtime is not modified.
After building the candidate service/runtime and its cache tests:

```sh
make -C foveation monado-lookup-probe
python3 build/monado-quest-gaze/scripts/macos/run-gpu-sync-service.py \
  --build "$PWD/build/monado-quest-gaze-build" \
  --output "$PWD/runs/monado-new-lookup-test" \
  --client "$PWD/build/foveation-tests/monado-lookup-probe"
```

`runs/foveation-extraction/validation.json` indexes the release extraction checks,
including pinned native/Rosetta tests, installed CMake consumer, GLES gradient,
explicit FDM precedence, representative D3D11 regressions and the v4 API probe.
The existing selecting GLES path also passes 80 frames with simulated gaze.
The newer [provider checks](dxmt/monado-provider.md) cover differing scene
extents. Game compatibility and headset quality remain unverified.

## Desktop hardening and maintained integration

The next [desktop validation milestone](desktop-validation.md) fixes acquisition
failure recovery and MSAA scene reporting, expands lifetime/resize/gaze-loss
coverage, and supplies `tests/run_desktop_suite.py`. The source composition is
locked in `integration.json`; KK/GLES additionally requires the existing local
unified-buffer prerequisite. Monado's focused lookup PR passes cross-platform
CI, while the helper library remains independently versioned.
