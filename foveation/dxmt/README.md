# DXMT shared-helper integration and offscreen validation

The maintained DXMT integration now uses `libthreshold_foveation` for Metal map
validation and cached inverse/forward/integer-load coordinate tables. Existing
D3D11/Unix-call interfaces and shader table offsets are preserved. This is
opt-in; the standalone implementation remains available with the build option
empty. Installed runtimes and original Wine prefixes were not changed.

## Source combination

`build/dxmt-shared-foveation`, branch `integration/shared-foveation`, starts at
the maintained `macos-xr-foveation-next` rebase `fcaae6d53d0aaad6bc4dc0e6604511d200cac6e2`.
The first offscreen suite exposed that this rebase lacked six later fixes from
the older foveation branch. They cherry-pick cleanly:

| Original commit | Behaviour brought forward |
| --- | --- |
| `0482175` | Two different source-image layouts in one pass |
| `98ea692` | Reconstruction for partial copies from warped images |
| `0492ab1` | Layout audit records |
| `585ce5c` | Compute/UAV writes mark image contents ordinary |
| `eea53ec` | Relayout before loading/blending over an image rendered with another map |
| `93fc562` | Report scene target sizes per frame |

The combination, with the shared-helper adapter and build changes, is the
`integration/shared-foveation` branch of `NikNakk/dxmt` (pinned in
`../integration.json`). `integrate.sh` checks it out with initialized
submodules, refusing to overwrite an existing output. A clone made from the
local repository shares its Git objects, so that repository must stay available.

The adapter commit also puts Metal's compiler module cache inside the build directory;
the original default cache path was outside the writable workspace.

## Reproduce

From the Threshold repository:

```sh
make -C foveation all
foveation/dxmt/integrate.sh
/opt/homebrew/bin/meson setup build/dxmt-shared-foveation-build build/dxmt-shared-foveation \
  --cross-file build/dxmt-shared-foveation/build-win64.txt \
  -Dbuildtype=release -Denable_tests=true -Dwine_builtin_dll=true \
  -Dnative_llvm_path="$HOME/Code/dxmt-toolchains/llvm-darwin" \
  -Dwine_install_path="$HOME/Code/wine-crossover/runtime" \
  -Dthreshold_foveation_root="$PWD/build/foveation-v0.1.0"
/opt/homebrew/bin/ninja -C build/dxmt-shared-foveation-build -j8
```

`TF_DXMT_SOURCE` overrides the local base repository and `TF_DXMT_SOURCE_OUT`
overrides the new source directory. The adapter compiles in the x86_64 native
Wine bridge, so it links the x86_64 slice of the pinned universal library. KK links the
arm64 slice of the same install. See [`../dependency.json`](../dependency.json).

The existing private D3D11 fixtures and helper DLLs live in the macOS-wine-xr
workspace. Stage a new test runtime/prefix using APFS clone-on-write, then
overlay paired PE/Unix DXMT outputs:

```sh
python3 foveation/dxmt/prepare_offscreen.py \
  --wine-source "$HOME/Code/macOS-wine-xr/build-in-process/wine-foveation-unified" \
  --prefix-source "$HOME/Code/macOS-wine-xr/build-in-process/prefix-warp" \
  --dxmt-build "$PWD/build/dxmt-shared-foveation-build" \
  --output "$PWD/build/dxmt-new-test"
python3 foveation/tests/run_dxmt_offscreen.py \
  --wine "$PWD/build/dxmt-new-test/wine" --prefix "$PWD/build/dxmt-new-test/prefix" \
  --fixtures "$HOME/Code/macOS-wine-xr/build-in-process" \
  --output "$PWD/runs/dxmt-new-shared-suite"
```

Both preparation and the runner require new output directories. The runner
writes helper DLLs into the supplied **test** prefix. `--only NAME` selects a
specific case. The shared dylib stays in the build prefix recorded in DXMT's
rpath, so retain that build when running the staged runtime.

## Results

`runs/dxmt-shared-foveation/validation.json` combines 13 passing cases and records
source/build hashes and the evidence logs. The loader trace confirms the cloned
runtime's `winemetal.so` loads the x86_64 shared foveation dylib.

- A 2048×2048 mapped scene rasterized to 1008×1008 passes integer-load,
  offset-load, point-sampling and bilinear-sampling checks through intermediate
  passes and final ordinary consumers. The initial mapped case has centre
  coordinate error at most 0.016 pixels and worst periphery error 3.223 pixels.
- Ordinary rendering passes its existing identity tolerance.
- Two-map reads, partial-copy reconstruction, compute-write transitions,
  late-bound reads and scissors pass.
- Loaded-image relayout passes with `DXMT_STAY_WARPED=external`. The harness's
  initial relayout case omitted this required setting and failed. With relayout
  explicitly disabled, the corrected negative control fails as expected. The
  original failed logs are retained rather than relabelled.
- Disabling shader read translation fails the mapped test as expected.
- The 512×512 depth/stencil stay-warped chain passes at 2× and 4× MSAA with axis
  rate 0.5 under its existing centre tolerances. Reduced-rate periphery remains
  approximate. The 2× full-rate control has zero final mismatches.

The earlier rebase-only suite's two-map, partial-copy, compute-write and relayout
failures are preserved in `runs/dxmt-shared-foveation-suite`. The suite after
recovering the six fixes is in `runs/dxmt-shared-foveation-integrated`; the
correctly configured relayout checks are in `runs/dxmt-shared-foveation-relayout`.

These are synthetic correctness checks, not game compatibility, headset or
performance results. The helper migration introduces no image copies; the
recovered relayout fix does perform a conversion when a loaded image's map
changes, whose cost has not been measured here.

## What is shared and what remains separate

Both the KK external-map path and DXMT native helpers now consume the common
library. DXMT still owns pass selection, shader translation, image-layout tags,
barriers, resolves and reconstruction. Vulkan's explicit FDM remains a separate,
authoritative source and its existing application offsets are untouched.

The shared-helper milestone above preserved the bridge-built map provider.
The next opt-in [Monado provider](monado-provider.md) now uses the runtime's
non-selecting extent lookup for intermediate targets. Its fixed and moving-gaze
fixtures validate scene-size following, reconstructed final pixels, ordinary
compositor bindings and session recreation. The legacy provider stays the default.

No headset test is needed to reproduce this milestone. Physical tracking, gaze
latency and visual quality remain later user-led checks.
