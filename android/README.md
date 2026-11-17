# Quest native OpenXR MVP

The app MVP is **Open Brush's Android OpenXR build, using Vulkan**, followed by
the dedicated Quest build once basic compatibility works. Open Brush already
has a Klepton target and the user has a working native macOS Unity/Metal build
for comparison. The generic Android OpenXR APK avoids making Meta-specific
features a prerequisite. See the project's
[platform documentation](https://github.com/icosa-foundation/open-brush-docs/blob/master/user-guide/platform-and-device-support.md).
Pin the actual APK and verify its chosen renderer before running it.

This directory now implements Android bootstrap/dispatch and a real Vulkan
rendering milestone. **Open Brush 2.32.0 reaches `FirstRunIntro` offscreen**
through Klepton and Monado, and scripted Monado controllers now create strokes
in its `Standard` state. Controlled stereo-pixel, image-reuse and action tests
pass. App visual correctness, physical controllers, haptics and headset
behavior remain unvalidated. See [graphics results](../docs/android/quest-openxr-mvp.md)
and [input/drawing results](../docs/android/quest-openxr-input.md).

## Build and check

Run these from the threshold-runtime root. Builds, Klepton, app trees, APKs and
runs still live in the alyx-native workspace, `THRESHOLD_WORKSPACE` (default
`~/Code/alyx-native`): the scripts and Makefile read it, and example paths such
as `workspace/quest-apps/...` and `runs/...` are relative to it.

```sh
make -C android check -j6
python3 -m unittest discover -s android/tests -p 'test_*.py'
make -C android render-fixtures -j6
```

Defaults use the existing `workspace/klepton-application-gaze` source,
`~/Code/OpenXR-SDK` headers/registry and Chromium's `ld.lld`. Override `KL`,
`XR_SDK`, `ELF_LD` or `OUT` as needed. Builds go only to `build/quest-mvp`.
The adapter uses official Khronos headers and generates its core 1.0 name
allowlist from the registry. Existing Klepton sources and Alyx binaries are
not edited. The original synthetic OpenXR loader functions are compiled under
private names in this build; `guest_loader.c` supplies the public guest doors.

The tests include:

- Native adapter validation: Android metadata removal/validation, filtered
  capabilities with host extension versions, extension function gating per
  instance, duplicate/unknown extensions, cyclic chains, API-version rejection,
  failed destruction, stale handles, instance limits and slot reuse.
- A freestanding `aarch64-linux-android24` ELF shared library executing through
  Klepton, with real import relocations. It uses direct `xrCreateInstance`,
  guest `dlopen`/`dlsym`, and `xrGetInstanceProcAddr`. A mock host requires exact
  system, predicted-time/period/shouldRender and quad-layer sentinels, so a
  synthetic Klepton answer cannot masquerade as native forwarding.

The Android fixture does not require an NDK: it uses compiler-provided standard
types and no Bionic/framework functions beyond Klepton-served imports. It
checks an Android-targeted ABI boundary, not full NativeActivity/Unity startup.
The mock deliberately tests dispatch using synthetic session/swapchain handles;
it does not establish a valid OpenXR render loop. The separate render fixture
does create a real session, device and swapchains as described below.

## Real Vulkan stereo fixture

```sh
python3 android/run-render.py --output runs/quest-new-array --layout array
python3 android/run-render.py --output runs/quest-new-separate --layout separate
python3 android/run-render.py --output runs/quest-new-control \
  --layout array --native-control
```

Every output must be new. The runner uses the existing isolated Monado GPU-test
harness with a simulated HMD and offscreen debug-image target, with one selected
Vulkan loader/ICD for service and client. It never selects the physical headset.
It needs process-inspection and temporary `launchctl` service access. The
installed service/configuration stays unchanged; the temporary service is
removed in the harness's cleanup path. Source/binary hashes and runtime/ICD
selection are recorded with the run.

The Android-targeted ELF creates Vulkan objects through Klepton and OpenXR
enable2, including the function-pointer callback from Monado into the guest's
selected Vulkan dispatch. It uses runtime-owned images, acquired/waited/released
according to OpenXR, and submits 80 frames with located per-eye poses/FOV.
The array and separate-eye variants each rotate through three images on the
tested runtime. There is no application GPU wait between queue submit and
image release; the fence wait guards command-buffer reuse on the next frame.
Shutdown requests STOPPING, ends the session and checks resource destruction.

`check_render.py` requires the actual composed left/right GPU samples to follow
red/blue → green/red → blue/green → red/blue, with repeated samples in each
phase and image reuse. It rejects wrong/stale eyes, missing phases and missing
GPU evidence. The native control compiles the same workload for macOS and
omits Klepton/Android adaptation. This is a correctness comparison, not a
performance benchmark. Compositor samples can repeat an application frame.

## Pinned Open Brush startup

The official public [2.32.0 release](https://github.com/icosa-foundation/open-brush/releases/tag/2.32.0)
contains `OpenBrush_OpenXR_2.32.0.apk`. Its URL, published hash, source revision
and observed identity are pinned in [openbrush-mvp.json](openbrush-mvp.json).
Download the APK into `workspace/quest-apks/`, then:

```sh
python3 android/prepare-openbrush.py \
  --apk workspace/quest-apks/OpenBrush_OpenXR_2.32.0.apk \
  --output workspace/quest-apps/openbrush-mvp-new
python3 android/run-render.py --output runs/quest-openbrush-new \
  --openbrush-root workspace/quest-apps/openbrush-mvp-new \
  --apk workspace/quest-apks/OpenBrush_OpenXR_2.32.0.apk --app-frames 600
```

Preparation verifies the release hash, runs `apktool d -s` with a local framework
cache, and records library/metadata hashes. A raw ZIP extraction is insufficient:
Klepton reads a text manifest and `apktool.yml` to identify the app and version.
The runner rejects binary/unexpected manifest metadata. Each app probe gets a
new userdata directory inside its run; real app saves/profiles are not reused.

`check_openbrush.py` requires the correct package/version, Monado Vulkan session,
focused state, requested Unity callbacks, `FirstRunIntro`, and changing nonblack
stereo compositor output. These are startup evidence, **not exact expected app
pixels or functioning input**. The bounded probe exits its process after the
callbacks; cooperative Unity app shutdown is not implemented. Optional library,
video-format and unsupported binding warnings remain recorded in the results.

## Other pinned Unity apps

`prepare-openbrush.py` and `run-render.py` take `--pin` (default:
`openbrush-mvp.json`). A pin whose `target` is not `openbrush` runs the generic
`quest_host --unity-app NAME` startup probe and `check_unity_app` validation.
That probe has no app-specific state, input or stage-reset checks. The first is
Open Blocks 0.11.1 ([results](../docs/android/quest-openblocks.md)), which passes the
600-callback offscreen startup probe after three small Klepton JNI additions
and a JNI array-argument decoding fix.
`run-headset.py --pin android/openblocks-0.11.1.json` runs it on PS VR2. The
app tree and APK are derived from the pin. `run-render.py --recenter` checks that any pinned app
follows a user recenter offscreen. See the
[headset notes](../docs/android/quest-headset-launch.md#options-hold-recenter-for-any-app-local-as-well-as-stage).

## GLES stereo fixture (ANGLE over XR_KHR_metal_enable)

```sh
android/angle/build.sh
make -C android gles-fixtures check -j6
python3 android/run-render.py --graphics gles --layout separate --output runs/quest-gles-separate-new
python3 android/run-render.py --graphics gles --layout array --output runs/quest-gles-array-new
```

Guests that enable `XR_KHR_opengl_es_enable` render with Klepton's GLES on
ANGLE (Metal). [`gles_metal.m`](gles_metal.m) creates the host session with
`XR_KHR_metal_enable`, imports Monado's Metal images into ANGLE, and orders
each release with a Metal shared event. Both layouts pass the same stereo
pixel checks as the Vulkan fixture. See
[GLES fixture results](../docs/android/quest-gles-fixture.md).

## SourceVR (Half-Life 2) NativeActivity app

```sh
python3 android/prepare-sourcevr.py --apk workspace/quest-apks/SourceVR-0.1.28.apk \
  --output workspace/quest-apps/sourcevr-hl2 --content "<Steam>/steamapps/common/Half-Life 2"
python3 android/run-render.py --graphics gles --pin android/sourcevr-0.1.28.json \
  --app-root workspace/quest-apps/sourcevr-hl2 --apk workspace/quest-apks/SourceVR-0.1.28.apk \
  --app-seconds 90 --output runs/sourcevr-hl2-new
```

The prepare script reproduces SourceVR's Java launcher (library graph, VR
overlays, content links, private `gameinfo.txt`, engine environment). The run
enters `liblauncher` through Klepton's NativeActivity door. Half-Life 2 reaches
its 3D main menu offscreen at ~60 fps. See [SourceVR results](../docs/android/quest-sourcevr.md).

## Native loader probe

The following passed on 1 November 2026 and creates no instance or session:

```sh
XR_RUNTIME_JSON="$PWD/build/monado-upstream-clean-desktop/openxr_monado-dev.json" \
  build/quest-mvp/quest_host --loader /usr/local/lib/libopenxr_loader.dylib
```

Result: three guest extensions (Android instance bootstrap and the two Vulkan
enable variants). The host runtime may support more; this adapter currently
exposes only its bounded MVP surface. Loader failure is final, with no fallback
to Klepton's synthetic runtime. A library without a working destroy entry point
is not a supported host.

## Controller actions and drawing

```sh
make -C android input-fixtures -j6
python3 android/run-render.py --output runs/quest-input-new --remote-input
python3 android/run-render.py --output runs/quest-drawing-new \
  --remote-input --openbrush-root workspace/quest-apps/openbrush-mvp \
  --apk workspace/quest-apks/OpenBrush_OpenXR_2.32.0.apk --app-frames 1200
```

The existing Monado remote driver supplies test controllers through a loopback
socket. The fixture verifies native Touch action binding, both hands' scalar,
vector/button states, press/release changes, grip/aim poses, tracking loss and
recovery. It retains the graphics/reuse checks. `--native-control` selects the
same workload compiled for macOS. No guest-side fake action-state backend is
used.

For the app, `--remote-input` enables the read-only IL2CPP state observer and
scripted trigger/brush motion. `--neutral-input` provides the matched zero-input
control. The positive pilot created seven strokes; the neutral control created
zero. Both reached `Standard`, so startup progression alone is not the input
acceptance gate. App validation requires the actual stroke-count observations.
This does not complete every tutorial/UI step or validate physical controllers.

## First user-run headset pilot

```sh
python3 android/run-headset.py --dry-run
python3 android/run-headset.py
```

Close any Alyx, GAV or other Monado session first, and connect PS VR2 and both
Sense controllers as for the working Alyx setup. This separate launcher selects
`monado-upstream-clean-headset`, imports the existing service's Sense calibration
and optical-tracking settings, and disables all remote/simulated input. It uses
MoltenVK for client/service, 50% render scale initially, a fresh app profile and
a temporary matching service. A detected simulated/offscreen fallback aborts
the pilot. It never changes the installed LaunchAgent or the Alyx profile.

The pilot now runs for three minutes after Unity startup (`--duration 180`),
with a separate outer watchdog and Ctrl+C to stop earlier. It waits for completed
compositor startup and rejects a late offscreen fallback before launching Unity.
App, service and timing logs go to a new timestamped
`runs/quest-headset-*` directory and its `-monado`/`-timing` companions. Exit is
still bounded process shutdown, not cooperative Unity app quit. Check stereo
orientation/FOV, head motion, controller poses, trigger drawing, sticks/buttons
and haptics. These checks remain manual; a successful process exit does not
mark hardware acceptance.

The first user runs are recorded in [the headset launch diagnosis](../docs/android/quest-headset-launch.md).
The user confirms stereo, head tracking and Sense painting with the corrected
launcher, including the corrected Options-hold recenter behavior. See the linked
diagnosis for its offscreen reproduction command and initial timing results.
Use `--scale 75` or `--scale 100` to increase per-eye resolution from the default
1000×1020 to 1500×1530 or 2000×2040, respectively. Scale applies to each dimension.
Dry-run mode checks
files, APK identity and the configured calibration without starting a service
or probing the headset.

## Current boundaries and next step

Only API 1.0 is accepted. Android initialization is local. Instance creation
consumes its sole supported `next` node (`XrInstanceCreateInfoAndroidKHR`) and
filters Android extensions out of the host request. Unknown chains, API layers,
vendor features and non-Vulkan graphics extensions are refused. Native handles
are preserved. Core 1.0 and enabled Vulkan extension functions are obtained
through the host loader's proc-address dispatch.

Direct imports currently cover the loader bootstrap exports; other core calls
must use proc-address dispatch. No direct-import trampolines for instance or
session functions exist yet. The test CLI enters a `quest_fixture` export or
uses Klepton's existing Android Unity driver for the pinned Open Brush startup.
It is not a general APK launcher. Initialization is single-shot before guest
threads and supports up to 16 live instances. Like OpenXR itself, callers must
coordinate instance destruction with outstanding calls. If host creation
succeeds but the host fails to supply its required destroy entry point, the
adapter refuses the instance; that broken host can leave its allocation alive
until process exit.

Next: validate remaining tutorial/UI interactions, inspect visual output, fix
measured Android/media gaps as needed, and prepare user-run headset checks.
Remote test-device actions and drawing are proven; physical Sense painting is
user confirmed. Haptics and performance remain untested. The measured APK uses enable2 and
proc-address dispatch; it has not required more direct core-import trampolines.

## Open Brush comparison

Compare the same scene/sketch, camera position and brush workload on:

1. The existing native macOS Unity/Metal build with Monado.
2. Android ARM64 Unity/Vulkan → Klepton → the same Monado runtime/HMD.

Record app versions/source revisions, graphics driver, effective eye size,
refresh rate, MSAA, foveation and quality settings. Match them where the builds
permit and document differences. Measure warm steady-state and cold shader
startup separately; record game CPU/GPU time, compositor cadence, missed or
repeated frames, memory and visible/input correctness. Keep tracing overhead
consistent. This compares complete application/graphics paths: any difference
cannot be attributed to Klepton alone, because Metal vs Vulkan, shaders and
platform-specific Unity settings also differ.

The public Android OpenXR APK is now staged locally; no dedicated Quest-store
APK or Oculus legacy path was run. Hardware validation remains user-run under
the Monado checkout's instructions.

## Importing a local APK

Provide a local APK to Threshold XR's **Import Quest APK…** tool or use the runtime's
shared `tools/quest_import.py` interface. Acquisition is separate: this runtime does
not sign in to stores, collect account tokens, list store libraries or download
store-owned APKs. Users supply APK files obtained separately; runtime compatibility
and the rights to use each app remain separate questions.

Inspection reports the package, version, architecture, engine and XR dependencies.
The Unity OpenXR adapter prepares supported ARM64 Unity builds; SourceVR's adapter
also asks for the campaign and installed retail content folders. Unsupported APKs
receive a specific explanation. Preparation does not establish headset compatibility.

See [APK inspection and preparation](../docs/android/apk-preparation.md) for CLI
examples, dependency setup and the legacy standalone pin helper.
