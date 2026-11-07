# Android OpenXR MVP: real Vulkan and Open Brush startup

1 November 2026. Android ARM64 code now reaches a real Monado Vulkan session,
and the public Open Brush Android OpenXR APK reaches its first-run introduction
offscreen. This is not headset acceptance or a playable-app claim.

Follow-up: [native input and app drawing](quest-openxr-input.md) now pass with
Monado's remote test controllers. Open Brush reaches `Standard` and creates
strokes, with a matched neutral-control check. The input limitations below
describe the original graphics milestone unless superseded by that record.

The implementation and reproduction commands are in
[quest-host](../../android/README.md). The working Alyx sources, launch profiles
and installed Monado service were not changed. Klepton's existing dirty libc
fix was retained. All new runtime objects are under `build/quest-mvp`; app
assets and userdata remain outside the root source index.

## Controlled graphics results

The same small C workload is compiled to Android ARM64 ELF and native macOS
ARM64. The ELF executes through Klepton. It creates a native OpenXR instance,
uses `XR_KHR_vulkan_enable2` with Klepton's Vulkan proc-address callback, creates
the physical/device/queue binding required by Monado, and renders into real
runtime-owned swapchains. No native rendering helper substitutes for the guest
command-recording/frame loop.

Both variants use the macOS Vulkan loader with MoltenVK selected explicitly,
and the existing `monado-upstream-clean-desktop` runtime/service. Monado uses
a simulated HMD and debug-image output. The loader returns native OpenXR
objects; the guest adapter consumes only Android bootstrap metadata.

| Run under `runs/` | Execution | Layout | App frames | Images per chain | Composed GPU samples | Result |
| --- | --- | --- | ---: | --- | ---: | --- |
| `quest-render-final-array` | Android/Klepton | 2-slice array | 80 | 3 | 81 | Pass |
| `quest-render-final-separate` | Android/Klepton | separate eyes | 80 | 3, 3 | 79 | Pass |
| `quest-render-final-native-array` | native control | 2-slice array | 80 | 3 | 79 | Pass |
| `quest-render-final-native-separate` | native control | separate eyes | 80 | 3, 3 | 79 | Pass |

Each run's `validation.json` requires all 80 guest frames, increasing predicted
display times, positive periods, repeated acquisition of multiple images, and
the exact GPU-composed stereo sequence red/blue → green/red → blue/green →
red/blue. Left/right interiors are checked; the distorted seam between eyes
is excluded. Invalid color pairs are failures, not filtered samples. Samples
are compositor frames and may repeat or skip an app image; 81 is not evidence
of 81 distinct application submissions.

The guest waits a fence before reusing its command buffer on the next frame,
but does not wait for GPU completion between queue submission and XR release.
Monado's shared-event handoff and image-ownership machinery carry that
ordering. The logs identify the no-queue-idle-wait handoff. Both layouts pass
the final cooperative session STOPPING/end and resource cleanup checks.
This bounded clear workload establishes correctness, not stressed latency,
heavy-shader synchronization coverage or equivalence to Unity workloads.

Six checker tests pass, including negative controls for a wrong/stale eye,
missing GPU evidence, a missing final reuse phase, bad frame times and a false
image-reuse report. The existing bootstrap/native boundary tests and ELF mock
fixture still pass. The first graphics pilot exposed an empty fixture
application name, rejected by the real loader; the final fixture supplies it.

## Open Brush result

Pinned asset: [OpenBrush_OpenXR_2.32.0.apk](https://github.com/icosa-foundation/open-brush/releases/tag/2.32.0),
243,258,700 bytes, SHA-256
`e9527d9e54138a7be71b980b3304b457bfc1b8c0971c2faa91e60a62ed02b9cd`.
The download matched the digest published in the official release metadata.
The release lists source revision
`c762836af3bc08a6370a27c372b1343f91ada7be`; this is release metadata, not an
independent reproducible-build verification of the APK.

The APK includes ARM64 `libmain`, `libunity`, `libil2cpp`, `libUnityOpenXR`,
the Android OpenXR loader and native plugins. Its boot configuration selects
UnityOpenXR. Vulkan selection is demonstrated by actual enable2 instance/device
creation and native session logs rather than inferred solely from APK strings.
The app creates Touch and Steam Frame action sets; input remains unvalidated.

Run `quest-openbrush-2.32.0-decoded-600` completed 600 Unity frame callbacks,
with the decoded identity `foundation.icosa.openbrush`, version code 20320000,
version 2.32.0. Unity reports:

```text
LoadingBrushesAndLighting → FadeFromBlack → FirstRunIntro
XR_SESSION_STATE_VISIBLE → XR_SESSION_STATE_FOCUSED
Runtime Name: Monado(XRT) by Collabora et al
```

The independent compositor readback contains 650 samples, 615 nonblack stereo
pairs and 142 distinct nonblack pairs. This proves evolving images reached
Monado; it does not establish that the displayed scene is correct. Unity
callbacks, compositor samples and distinct app frames are separate counts.
`startup-validation.json` explicitly leaves input, headset and app-pixel
correctness unvalidated. The final preparation/runner repeat is recorded under
`quest-openbrush-2.32.0-final` with its own hashes and validation file.

The initial raw ZIP stage let Klepton fall back to its historical Beat Saber
package/version. The corrected stage uses `apktool`'s decoded manifest and
version metadata; `prepare-openbrush.py` now verifies the pinned APK and
generates that stage, and the runner rejects missing/binary/wrong manifests.
All probes used new userdata under their individual run directories.

## Remaining work

- **Interaction:** remote action probes and positive/neutral drawing controls
  pass; the user has also confirmed physical Sense painting. Haptics and more
  UI interactions remain to check. The rejected optional Steam Frame profile
  does not prevent the accepted Touch bindings from working.
- **Visual correctness:** the user confirms stereo and head tracking. Detailed
  FOV, controller alignment, rendering quality and resizing checks remain.
- **Android/media gaps:** logs contain optional native-library lookup failures
  and repeated Android video output-format warnings. The app nevertheless
  reaches `FirstRunIntro`; do not infer that audio/video/import paths all work.
- **Lifecycle:** the controlled fixture shuts down cooperatively. The bounded
  Unity probe exits its process; a production launcher needs cooperative app
  exit, runtime loss and repeated-session handling.
- **Hardware and comparison:** retest the Options-hold stage correction described
  in [the headset notes](quest-headset-launch.md), then compare a matched scene
  and settings against the existing native Unity/Metal Open Brush build.
  Nothing here measures or attributes a performance difference to Klepton.

Physical headset presentation, head tracking and Sense painting are user
confirmed. No installed service change, legacy Oculus API runtime, ANGLE/GLES
integration or dedicated Quest-store APK execution is included.
