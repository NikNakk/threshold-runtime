# First Quest headset launch: offscreen fallback and short callback budget

Follow-up: the user reports the corrected launch runs. In
`quest-headset-20261101T201500Z`, Monado enumerates `PS VR2` at 4000×2040,
completes compositor warm start and presents actual headset frames. During
inspection, the presented-frame CSV already contained 3,367 rows and Open Brush
had reached `Standard`; the run was still active. This confirms presentation
startup. The user subsequently confirmed stereo, head tracking and Sense
painting work. Haptics and a matched performance comparison remain unvalidated.
The runtime configuration was left unchanged.

## Open Brush on the installed KosmicKrisp service

The previously confirmed headset pilot used the MoltenVK path. On the
installed KosmicKrisp stack, Open Brush requests RGBA8 sRGB swapchains.
Monado's legacy IPC path explicitly allocates surfaces only for BGRA8.
The RGBA request fell back to exporting the IOSurface from an ordinary
driver image. The export returned null, and the failed swapchain reply
omitted the ID array the client was waiting to read.

Open Brush now selects a matched Monado client that allocates private
RGBA IOSurfaces and sends their Mach ports over the existing XPC path.
The Vulkan client wraps the same storage. A headset run verified private
IOSurface publication for both swapchains, session focus and repeated
projection submissions. The server-side error-reply patch is separate
and belongs in the next service build.

## Options-hold stage reset

The user reported no visible recenter on a long right Options hold. The same
hardware run logs two successful `STAGE recentered from right Sense Options
hold` messages: the gesture reaches Monado and is not a missing button binding.

An isolated simulated-device run (`quest-openbrush-stage-reset-probe`) injected
a one-metre stage shift and 90-degree yaw through libmonado. The unmodified
APK reports Unity `allow_recentering=1`, receives the STAGE change event, then
creates a LOCAL reference space and submits subsequent frames there instead
of its original STAGE space. This loses the runtime's changed stage origin.

The Open Brush host now calls the shipped Unity OpenXR plugin's exported
`NativeConfig_SetAllowRecentering(false, 1.5f)`, matching the explicit
`OpenXRSettings.SetAllowRecentering(false)` in the existing native macOS port.
This policy is confined to the Open Brush launcher; core OpenXR dispatch and
Monado are unchanged. `QXR_APP_ALLOW_RECENTERING=1` restores the old behavior
for a diagnostic control.

The repeatable offscreen acceptance command is:

```sh
python3 android/run-render.py --output runs/quest-stage-reset-new \
  --stage-reset --openbrush-root workspace/quest-apps/openbrush-mvp \
  --apk workspace/quest-apks/OpenBrush_OpenXR_2.32.0.apk --app-frames 1200
```

It requires the stage-change event and continued submission in the original
STAGE space after the change; `stage-reset.json` records the result. The offset
is restored on exit, and only the runner's isolated simulated service is used.
The corrected run, `quest-openbrush-stage-reset-fixed`, passes: all 1,200 Unity
callbacks complete, the stage event arrives, later layers keep the original
STAGE space, and located views reflect the injected translation/yaw (roughly
one metre on Z and quaternion Y −0.7 instead of near zero). Bootstrap/dispatch
checks and all 16 Python regression tests also pass. The user subsequently
confirmed the physical Options-hold recenter works well in
`quest-headset-20261101T203458Z`.

## Resolution and initial timing

The same run used launcher default `--scale 50`. Composition traces confirm
1000×1020 per-eye source images; the physical output remains 4000×2040 at
90 Hz. `--scale 75` requests 1500×1530 per eye, and `--scale 100` requests
2000×2040. Scale applies to each image dimension, so 100% uses four times the
eye-image pixels of 50%. The launcher currently accepts 20–100.

`runs/quest-headset-20261101T203458Z/performance-snapshot.json` records a
snapshot covering the first 146.09 seconds of submitted XR frames. Excluding
the first five seconds, app submission averages 88.87 fps; compositor selection
averages 89.91 Hz. 18.19% of compositor selections reuse their previous client
frame, yielding 73.56 new source frames per second. In the last 60 seconds,
submission is 89.79 fps, reuse 19.11%, and new sources 72.74 fps. The repeat
metric compares client frame IDs, rather than swapchain indices or pixels.
It measures the source selected for composition, not physical scanout.

App submission intervals have median 11.14 ms and p95 13.19 ms. The whole
post-startup snapshot includes a 620.76 ms outlier; the last-minute maximum
is 32.36 ms. These are an initial light-scene observation, not a sustained
painting benchmark or a performance comparison against native Unity/Metal.

1 November 2026. The user ran the first launch without the headset connected,
then a second with it connected. A subsequent independent test program worked.
No agent-run hardware retry was performed.

The disconnected run (`quest-headset-20261101T200756Z`) selected an offscreen
target. The connected run (`quest-headset-20261101T200819Z`) found PS VR2 and
both Sense controllers, started optical tracking and created Open Brush's
native Vulkan session. It nevertheless logged:

```text
macOS display: 'Built-in Retina Display' 1710x1107
Could not find a display named 'PS VR2' or a 4000-pixel-wide fallback
Debug image target used
```

Thus USB/tracking discovery succeeded but headset presentation did not. The
connected run's `presented`, `present`, `vblank` and compositor-GPU CSV files
contain headers but no presented-frame rows. Its offscreen composition and app
pacing traces are populated. The logs establish missing display enumeration at
service startup; they do not establish a general Monado/PS VR2 failure or why
the display was unavailable at that particular instant. The independent working
test remains relevant evidence that the hardware/runtime can present.

Open Brush reached `Standard` and completed callback 1799 before exiting with
status 0. Its XR pacing spans about 17 seconds. This was the launcher's intended
1,800-callback stop, not an application crash. At headset frame rates that budget
was too short for putting the headset on and doing an interactive check.

Two launcher defects are repaired:

1. The matching-service IPC socket becomes available before compositor target
   selection finishes. Reading the service log once at that point could miss
   a later offscreen fallback. The client now waits for completed compositor
   startup, rejects simulated/offscreen targets and records `headset_not_ready`
   without starting Unity when presentation setup fails. Regression tests cover
   the actual late-fallback ordering, including warm-start after fallback.
2. Hardware runs now use a three-minute wall-clock duration after Unity startup,
   with an independent outer watchdog, rather than a 1,800-callback interaction
   window. Fixed-frame offscreen tests retain their existing behavior.

The new binary was rebuilt. Six readiness tests plus the ten existing Python
tests pass; bootstrap/native boundary regressions and a dry run are checked.
The corrected hardware path has not yet been accepted on a headset.

Retry after closing the working test program and any other Monado session:

```sh
python3 android/run-headset.py
```

If display selection still fails, the launcher now reports it explicitly and
points to the service log rather than running invisibly offscreen. The installed
service configuration, Alyx launcher and calibration remain unchanged.

## Options-hold recenter for any app (LOCAL as well as STAGE)

Open Blocks on PS VR2 recentered badly while Open Brush, Alyx and Windows apps
were fine. Cause: the Options hold moved only STAGE. Unity's OpenXR plugin
with its default `allow_recentering=1` (Open Blocks; Open Brush without the
launcher override) reacts to any reference-space change by creating a new
LOCAL space and rendering there. In OpenXR, and on Quest and SteamVR's
seated origin, a user recenter moves LOCAL. Monado's hold never did, so those
apps stayed off-centre.

Fix, in the Monado fork (`workspace/monado-claude-upstream-clean`), not the
apps or the Quest host:

- `ipc_server_floor_calibration.c`: after a successful STAGE recenter, the
  hold also calls `xrt_space_overseer_recenter_local_spaces`. STAGE users
  (Alyx, Windows apps, Open Brush with its override) only see an extra LOCAL
  change event.
- `b_space_overseer.c`: `recenter_local_spaces` now also moves every
  application's own LOCAL/LOCAL_FLOOR. PS VR2 uses per-app local spaces,
  which previously stayed put despite the event. Each space moves in its own
  parent: yaw and x/z from the head, height kept. A per-app LOCAL_FLOOR under a
  managed stage stays on the stage floor.
- `tests_floor_calibration`: new case covering shared and per-app spaces after
  a turn-and-walk followed by the hold's STAGE plus LOCAL recenter.

Offscreen acceptance, `run-render.py --recenter` (any pinned app). The Monado
remote head turns 90° and steps about 1.4 m away, then the probe does what the
hold does through libmonado. The same happens again with a -60° turn. After
each recenter, the app's own located view must be back at its origin, facing
forward (within 5 cm and 3°; view 0 is the left eye, so x ≈ -0.032 m).
`--stage-only-control` reproduces the old hold.

| Run | App, Unity recentering | Result |
|---|---|---|
| `quest-openblocks-recenter-stage-only-4` | Open Blocks, default | fails as expected: view stays 1 m off, 90° turned |
| `quest-openblocks-recenter-1` | Open Blocks, default | **pass**; Unity creates a new LOCAL per change event |
| `quest-openbrush-recenter-unity-default-2` | Open Brush, `QXR_APP_ALLOW_RECENTERING=1` | **pass** |
| `quest-openbrush-stage-reset-after-local-recenter` | Open Brush, override (STAGE) | existing stage-reset test still passes |

Limits: the remote builder's STAGE is its root and cannot be offset, so this
test covers the LOCAL path with shared local spaces. Per-app spaces are
covered by the unit test. The STAGE path is covered by `--stage-reset` on the
simulated builder. Neither offscreen builder runs the Sense Options hold
itself, so hardware confirmation is still needed. After a recenter, a
Unity LOCAL app places its floor a fixed height below the LOCAL origin rather
than at the measured floor. Exposing `XR_EXT_local_floor` through the bridge
might let Unity use the real floor, but this is untested.

Both Monado builds (`monado-upstream-clean-desktop`, `-headset`) were rebuilt.
The OpenXR runtime library and libmonado must be rebuilt with the service:
the IPC client refuses a service whose git tag differs.
