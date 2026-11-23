# Desktop consolidation and hardening

The map/provider work has reproducible desktop correctness tests. It remains
opt-in. Installed runtimes, game profiles and hardware settings are unchanged.
The shared library remains the independent `threshold-foveation` v0.1.0 release;
Monado owns runtime policy/maps and DXMT/Mesa own rendering transformations.

## Correctness fixes

- The Wine bridge prepares/binds implicit Monado maps **before** native image
  acquisition. A failed provider lookup or binding therefore cannot consume an
  image while returning a failed acquire to the application. The legacy provider
  retains its original ordering and successful native result codes.
- Unsupported map capability is an explicit provider error. Invalid returned
  maps are rejected. Disabled maps clear the frame selection and can be enabled
  again. The native helper owns a retained snapshot independently of the runtime
  borrow and renderer references.
- Borrowed Monado maps have independent per-array-layer lifetimes through policy
  changes and disable/re-enable. Cache tests also preserve released-image map
  associations. GPU-less tests explicitly skip; the full desktop suite requires
  real GPU execution and does not count those skips as rendering validation.
- DXMT's scene-size report includes multisampled colour targets when the existing
  depth/MSAA attachment opt-in is enabled. Previously the report excluded them,
  so the provider never followed their dimensions despite supported mapped
  rendering. Default reporting is preserved.

A test-only OpenXR runtime shim injects a failed lookup, an invalid map and a
successful disabled-map result. Production runtime/bridge code has no test
fault switches. The previous acquire implementation fails the unchanged-output
index assertion under the injected error. The corrected implementation retries
successfully with no intervening native acquisition, across session recreation.

## Compatible source composition

[`integration.json`](integration.json) records the source commits and tree
identities. There are two Monado combinations:

- [PR #10](https://github.com/NikNakk/monado/pull/10) adds the lookup and opt-in
  simulated gaze/loss on maintained base `1f468301`. Linux, Windows, Android,
  macOS and contribution checks pass for its formatted lookup head `1113415c9`; the follow-up `b7b2dd9d4` removes a duplicate FOV service query and has its own CI run.
- The complete KK/GLES fixture also requires the unified native-buffer/IOSurface
  work already present in the local Monado base `0a78d70db`. The composed local
  integration is `5b2b36f49`, tree `c2d9dfa875b7ff2e84c0ce3dd94b45185c145037`.
  Since 22 November that prerequisite and the full stack are published as
  `integration/foveation-full-stack`; `integration/foveation-shared-profiles`
  adds the threshold-foveation profile mathematics on top, and the pinned
  `integration/foveation-image-maps` (23 November) adds image maps and profiles.
  The suite's recorded results predate that pin. The lookup PR stays separate from that larger body of work.

The first maintained-only combined run passed DXMT but failed GLES during KK
compositor readback. The composed source restores the passing GLES route.
The suite checks the source tree and library receipt before running, rejecting
that incompatible combination up front rather than treating mixed versions as
validated. The local prerequisite can be composed reproducibly:

```sh
python3 foveation/monado/integrate.py --output build/monado-foveation-composed
```

This checks the pinned branch commit out of the local `~/Code/monado-2` (or the
fork) and verifies its tree. It does not alter the original checkout. Build arm64 service/native and
x86_64 client outputs from the same composed source and feature configuration.

The Wine provider and DXMT changes are branches in their own repositories,
pinned in `integration.json`. Their build/staging recipe is in
[the provider notes](dxmt/monado-provider.md). Both driver architectures use the
same pinned universal helper install.

## One regression command

After building the probes and staging a test Wine runtime/prefix with the paired
DXMT and OpenXR PE/Unix files:

```sh
make -C foveation dxmt-monado-probe monado-fault-runtime explicit-fdm-precedence
python3 foveation/tests/run_desktop_suite.py \
  --wine build/dxmt-foveation-expanded-test/wine \
  --prefix build/dxmt-foveation-expanded-test/prefix \
  --runtime build/monado-foveation-full-stack-x86_64/openxr_monado-dev.json \
  --build build/monado-foveation-full-stack-arm64 \
  --source build/monado-foveation-full-stack \
  --fixtures "$HOME/Code/macOS-wine-xr/build-in-process" \
  --kk-icd build/mesa-quest-gles-kk/src/kosmickrisp/vulkan/kosmickrisp_mesa_devenv_icd.aarch64.json \
  --zink build/mesa-quest-gles-zink --gles-binaries build/quest-foveation \
  --output runs/new-foveation-desktop-suite
```

Use a new output directory. The command records library/source pins and binary
hashes, rejects artifacts changed during execution, and stops on a failed
acceptance gate. It uses a prepared cloned Wine prefix; helper DLL writes never
target an installed game prefix. Hosted Monado CI checks builds/policy and skips
unavailable Metal tests; this desktop command is the GPU integration layer.

Coverage includes native/Rosetta helper tests, 1,522 assertions in six Monado
Metal cache cases, 82 policy assertions, fixed/runtime maps, injected failure
recovery, invalid and disabled maps, changing scene resolution, synthetic gaze
loss/recovery, D32 depth with 2x/4x MSAA and resolve, and the 13 existing DXMT
regressions. The GLES fixture checks 80 rendered frames and composed stereo
pixels. Explicit FDM is tested with a conflicting runtime map and remains
authoritative. Renderer audit gates require actual mapped scene passes and
ordinary final passes/bindings, not just visually plausible output pixels.

## Timing and asynchronous frames

The D3D11 fixture also supports `run_dxmt_monado.py --timing`, `--timing --fixed`
and `--timing --baseline`. Timing mode disables Metal validation and per-pass
traces, records D3D11 GPU timestamps around scene rendering/reconstruction, and
measures CPU acquisition including runtime map preparation/binding. It reads
back only the final frame of each cycle and collects queries after submission,
removing the correctness fixture's per-frame readback barrier. The final pixels
and complete session recreation must still pass.

These are synthetic gradient-scene measurements. They do not predict the return
from foveating an expensive game shader. Map-profile differences, relayout cost,
CPU scheduling, the compositor and thermal state affect comparisons. An ordinary-versus-foveated result measures the cost/savings of foveation, not
a consolidation penalty. Equivalent-work comparisons must keep the map/profile,
update schedule, cache behaviour and renderer operations fixed. See
[the performance investigation](performance.md). Default-provider decisions
also require matching the legacy angular policy; no compute penalty is accepted
merely to obtain cleaner ownership.

## Remaining desktop work

- Separate/alternating-eye rendering and multithreaded recording coverage.
- Arrays, multiple render targets, stencil-specific behaviour, partial coverage,
  depth occlusion and more complex resolve/copy chains through the provider.
- Broader KK/GLES intermediate/stay-warped rendering. Its current final-eye path
  is deliberately restricted; it does not yet match DXMT's intermediate-image
  coverage. Explicit FDM must remain authoritative during that work.
- Representative desktop applications, sustained memory/cache behaviour, gaze
  sampling age and heavier shader/performance workloads.

Physical headset acceptance is a separate requirement. None of the above results
claim headset quality, game compatibility or a general performance improvement.

## Angular-policy parity candidate

Use `--angular` on the suite above with the cloned
`build/dxmt-foveation-angular-test/{wine,prefix}` to exercise MNDX v5. The suite
also runs the portable angular history/validation tests and the native Metal
legacy parity/cache tests. `monado_lookup_probe.mm` additionally checks the
public v5 configuration, unsupported combinations, cache hits and lifetimes.
The native Metal test compares all 96 descriptor floats and 561 coordinate
samples per case against frozen legacy code, across asymmetric/overlapping
views and extent/FOV changes. ARM and Rosetta pass. Short simulated-HMD checks
pass fixed maps, resize/gaze loss and lookup retry; the full angular suite is
recorded separately under `runs/foveation-angular-desktop`.

The first `runs/foveation-angular-fixed` attempt used an older x86 runtime
before its build completed and failed function resolution; it is not a pass.
`runs/foveation-angular-fixed-built` uses the completed paired builds and passes.
Native all-target x86 building also exposed an unrelated constellation replay
link against ARM-only Homebrew Ceres; the requested x86 runtime and angular test
targets build successfully. Hardware tests and performance parity are separate.

The full angular suite passed all 17 top-level checks, including the 13 nested
DXMT regressions, GLES rendering and conflicting explicit FDM. Final evidence:
`runs/foveation-angular-evidence/validation.json`. Each architecture passed
90,944 exact-map/cache assertions; portable policy tests passed 47 assertions.
The tested source was followed by a license-text-whitespace-only commit, verified
to preserve its non-whitespace contents. Both runtime architectures were rebuilt;
final equal-profile timing/audit controls pass on those builds. Maintained-source
formatting and REUSE source licensing pass. The composed prerequisite tree's
separate licensing scan still flags the pre-existing Sense toolkit license
archive metadata; the angular files and maintained review slice pass.
