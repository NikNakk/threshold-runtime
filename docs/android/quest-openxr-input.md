# Quest OpenXR input: actions and drawing

1 November 2026. Open Brush's Android ARM64 build now responds to Monado
controller actions and creates strokes offscreen. A matched neutral run creates
no strokes. This establishes the application input path with test devices;
the user subsequently confirmed physical PS VR2 stereo, head tracking and
Sense painting. Haptics remain untested. See [the headset notes](quest-headset-launch.md)
for the Options-hold recenter diagnosis and correction.

## The previously rejected binding

The exact rejected profile in the first app run was
`/interaction_profiles/valve/frame_controller_valve`. It is optional in this
APK. Its Touch bindings were accepted, and the action fixture independently
observes `/interaction_profiles/oculus/touch_controller` on both hands.
The bridge keeps the unsupported-profile error rather than translating the
Steam Frame profile or inventing successful bindings.

## Test backend and real action path

The existing Monado remote driver exposes a head and two Index test controllers.
Its native binding machinery emulates the requested Touch profile. The new
`quest-host/remote_input.py` sends the driver's `mndrmt3` packets to its existing
loopback-only TCP endpoint. No Monado source, installed service, or production
device behavior was changed. The runner selects the remote builder explicitly,
uses a fresh service/socket/Mach endpoint, and cleans it up afterwards.

```text
scripted test poses and controls → Monado remote devices
  → Monado native OpenXR action binding/sync/location
  → guest OpenXR proc-address dispatch → Android ARM64 application
```

The Quest adapter does not manufacture action states. The test receiver uses
normal `xrCreateAction`, suggested Touch bindings, subaction paths, action
spaces, attachment, `xrSyncActions`, state queries and `xrLocateSpace`.

Five phases exercise neutral active hands, distinct values on each hand,
exchanged values/buttons, loss of the right controller and its return at a new
pose. Each phase advances only after the receiver acknowledges all expected
values and poses. The receiver verifies:

- trigger and squeeze floats, thumbstick vectors and X/A button states per hand;
- button down/up and analog `changedSinceLastSync` observations;
- active/inactive states and neutral values when the right device disappears;
- grip and aim poses relative to the LOCAL reference space, including recovery;
- the live Touch interaction profile for both hands.

The same receiver and Vulkan render workload compile to Android ARM64 ELF
(executed through Klepton) and native macOS ARM64 (a control, not the native
Unity Open Brush build). Both final runs pass all five phases and change-mask
checks alongside the exact stereo-pixel and recycled-image acceptance gate:

| Run under `runs/` | Mode | Verified phases | Rendered frames | Compositor samples |
| --- | --- | --- | ---: | ---: |
| `quest-input-android-final` | Android/Klepton | 0–4 | 80 | 80 |
| `quest-input-native-final` | Native control | 0–4 | 80 | 79 |

Each run has `input-validation.json` and a sender journal. TCP send counts alone
are not consumption proof: the receiver's action/pose observations are the
acceptance evidence. The protocol is local and tied to this Monado revision;
packet layout and hand/value offsets have unit coverage. The remote backend
does not establish physical Touch or Sense hardware behavior.

## Open Brush drawing vs neutral control

The pinned public Open Brush 2.32.0 APK and decoded metadata are the same as in
the [graphics MVP](quest-openxr-mvp.md). Each run uses a new userdata directory.
With remote test controllers, the app reaches `Standard`. After `FirstRunIntro`
appears, the positive script alternates right-trigger presses/releases and moves
the right controller through a short horizontal brush path. The neutral control
holds both controllers steady and never presses the trigger.

`openbrush_probe.c` is an opt-in **read-only** observer. On the existing Unity
frame thread it resolves the guest's exported IL2CPP APIs and reads
`SketchMemoryScript.StrokeCount`, `TutorialManager.IntroState`, and
`App.CurrentState` using metadata and property getters. It does not patch game
memory, skip the introduction, set application state or create strokes through
an API. Missing metadata or getters produce unavailable evidence rather than
invented values. It is disabled for ordinary graphics runs.

| Run under `runs/` | Unity callbacks | App state | Stroke count |
| --- | ---: | --- | --- |
| `quest-openbrush-drawing-pilot` | 1,200 | Standard | 0 → 7 |
| `quest-openbrush-neutral-control` | 1,200 | Standard | remains 0 |
| `quest-openbrush-drawing-final` | 1,200 | Standard | 0 → 6 |

Both runs have native Monado Vulkan sessions, focused state, decoded package
identity, changing nonblack stereo GPU output and valid read-only snapshots.
The positive run reaches a later tutorial state; the neutral run remains at the
initial brush-stroke prompt. Reaching `Standard` alone is therefore **not**
evidence that input worked: the changing stroke count is the distinguishing
observation. `quest-openbrush-drawing-final` records the integrated automatic
acceptance repeat with its own hashes and `startup-validation.json`.

The intro tutorial is not fully completed: panel scrolling/selection and the
remaining UI steps still need validation. Stroke existence is not proof of
correct brush geometry, stereo rendering, user comfort or performance.

## Reproduce

From the workspace root, after the pinned APK preparation described in
[quest-host](../quest-host/README.md):

```sh
make -C quest-host input-fixtures -j6
python3 quest-host/run-render.py --output runs/quest-input-new --remote-input
python3 quest-host/run-render.py --output runs/quest-input-control-new \
  --remote-input --native-control
python3 quest-host/run-render.py --output runs/quest-drawing-new \
  --remote-input --openbrush-root workspace/quest-apps/openbrush-mvp \
  --apk workspace/quest-apks/OpenBrush_OpenXR_2.32.0.apk --app-frames 1200
python3 quest-host/run-render.py --output runs/quest-neutral-new \
  --remote-input --neutral-input --openbrush-root workspace/quest-apps/openbrush-mvp \
  --apk workspace/quest-apks/OpenBrush_OpenXR_2.32.0.apk --app-frames 1200
```

Use new output names. These commands need the existing isolated harness's
process/launchctl permissions and loopback sockets. They use offscreen output
and do not access the physical headset. The runner enforces a finite client
timeout; a timeout is failure. Journals use `CLOCK_MONOTONIC` for their common
clock. Source and binary hashes are saved in each run manifest.

Ten protocol/checker tests and the existing bridge/ELF bootstrap regressions
pass. The final test services exited cleanly. The active Alyx/Klepton tree
retains its pre-existing libc change; this work adds no edits there.

Next: validate remaining tutorial/UI interaction and inspect app visual output,
then prepare user-run PS VR2/Sense checks. Physical controller mappings, Touch
sensor emulation differences, haptic delivery, app shutdown/restart and matched
native Unity/Metal performance remain separate gates.
