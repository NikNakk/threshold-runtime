# Quest host: Open Blocks 0.11.1 first run

1 November 2026. The second Android OpenXR app through the Quest host, chosen
because it is a different Unity app (Unity 2022.3.62f2, Vulkan only) with a
public generic OpenXR APK and no Meta entitlement gate. Its
`OculusAuth.cs` entitlement check is commented out at the pinned revision.

| | |
|---|---|
| Release | [0.11.1](https://github.com/icosa-foundation/open-blocks/releases/tag/0.11.1), source `cd138d95` |
| APK | `OpenBlocks_OpenXR_0.11.1.apk`, 188,711,599 bytes, sha256 `ced63e5f…44c8` (matches GitHub's digest) |
| Package / version | `foundation.icosa.openblocks` / 110010 |
| Pin | [quest-host/openblocks-0.11.1.json](../quest-host/openblocks-0.11.1.json) |

Native libraries beyond Open Brush's set: `libdraco_unity` (mesh compression),
`libNativeSpatial`, `libovrplatformloader` (Meta Platform SDK loader) and
`libsteam_api` (Steam on Android).

## Commands

```sh
python3 quest-host/prepare-openbrush.py --pin quest-host/openblocks-0.11.1.json \
  --apk workspace/quest-apks/OpenBlocks_OpenXR_0.11.1.apk \
  --output workspace/quest-apps/openblocks-0.11.1
python3 quest-host/run-render.py --output runs/quest-openblocks-0.11.1-startup-1 \
  --pin quest-host/openblocks-0.11.1.json --app-root workspace/quest-apps/openblocks-0.11.1 \
  --apk workspace/quest-apks/OpenBlocks_OpenXR_0.11.1.apk --app-frames 600
```

A pin whose `target` is not `openbrush` runs `quest_host --unity-app NAME`.
Klepton's per-title special cases don't apply to the name `openblocks`. The run
gets its own `quest-openblocks` profile key. Open Brush's recentering override is
not applied. Validation uses the generic `check_unity_app` (package/version,
Monado Vulkan session, focus, all callbacks, changing nonblack stereo output).
It has no app-state milestone. Input and stage-reset modes remain Open Brush only.

## Result: `quest-openblocks-0.11.1-startup-1` (client exit 250)

Passed: pinned APK, Android metadata, Monado Vulkan session, session reached
FOCUSED, offscreen simulated service, and changing nonblack stereo output
(274 compositor samples, 263 nonblack, 4 distinct pairs). Failed: completion,
because Unity callback 240 was the last logged before the abort.

Observed along the way, none fatal:

- Unity requested `XR_BD_controller_interaction` (PICO 4 profile). The bridge
  correctly does not offer it, and its binding suggestion fails with
  `XR_ERROR_PATH_UNSUPPORTED`. The Touch bindings are unaffected.
- `SteamAPI_Init` fails (no `libsteamclient.so`) and the app logs
  "Steamworks unavailable" and continues.
- Unity probes `liblib*.so` names first and then succeeds via `findLibrary`.
  This is normal Unity behaviour.

**Stop:** `android/os/Process.myPid()I` had no host implementation in Klepton's
JNI tables. With `KL_PERMISSIVE=0` that is fatal by design.

## Klepton changes and result: `quest-openblocks-0.11.1-startup-4` (pass)

Three changes in `workspace/klepton-application-gaze`, each driven by the
next strict-mode stop:

1. `Process.myPid()I` returns the host `getpid()`. It sits beside `myTid` in
   `runtime/jni/kl_jni_looper.c`.
2. `ActivityManager.getProcessMemoryInfo([I)` returns one
   `Debug$MemoryInfo` per pid, and `Debug$MemoryInfo.getTotalPss()I` reports
   this process's `phys_footprint` in KiB. That is the same footprint the
   low-memory notification uses, exposed as `kl_mem_footprint_bytes()`.
   Open Blocks reads it in `MemoryInfoText.GetAndroidMemoryInfo` to size its
   vertex limit. Unity asks for the erased `[Ljava/lang/Object;` return type,
   and Klepton's existing argument-only match resolves it (logged).
3. **Bug fix in `runtime/kl_jni.c`:** both argument decoders skipped `[` and
   then decoded the element type, so a primitive array argument was read as
   that primitive. In the `Call*MethodA` path an `int[]` reference was cut to
   32 bits (startup-3 faulted at `klj_arr` on `0x2a36030` for `0x102a36030`).
   In the varargs path a `float[]`/`double[]` would have been read from the FP
   register bank. Any array argument is now a reference.

Startup-4 passes every `check_unity_app` stage: client exit 0, all 600 Unity
callbacks, focused Monado Vulkan session, 749 compositor samples (670 nonblack,
79 distinct pairs). The left/right eye samples go grey (~250 compositor frames), black,
then purple and a stable warm beige. That is consistent with a loading view
followed by the scene, but nobody has looked at the images. The Open Brush
startup regression (`quest-openbrush-regression-after-jni-arrays`) also passes
after these changes (FirstRunIntro, 138 distinct pairs).

Not validated: what the scene looks like, controller input, headset, haptics.
Scripted input (`run-render.py --remote-input`) remains Open Brush only.

## PS VR2 headset run (user-run)

`run-headset.py` takes the same `--pin`. It derives the app tree
(`workspace/quest-apps/<target>-<release>`) and APK from the pin, and
`--app-root` overrides the tree. Everything else matches the Open Brush pilot.
It uses the matching temporary Monado service with the installed Sense
calibration, never changes the installed LaunchAgent, refuses an offscreen
fallback, and stops after `--duration` seconds or on Ctrl+C.

```sh
python3 quest-host/run-headset.py --pin quest-host/openblocks-0.11.1.json --dry-run
python3 quest-host/run-headset.py --pin quest-host/openblocks-0.11.1.json
```

Open Blocks enables Unity's Oculus Touch Controller Profile (plus the PICO 4
profile, which is refused as offscreen). Sense controllers therefore arrive
through Monado's Touch binding, as for Open Brush. Unlike Open Brush, no
recentering override is applied, so Unity keeps the app's own recentering
policy. The first headset run worked apart from recentering. That is now fixed
in Monado: the Options hold also recenters LOCAL. See [the headset notes](quest-headset-launch.md#options-hold-recenter-for-any-app-local-as-well-as-stage).

Manual checks: stereo orientation/FOV, head tracking, both controller poses,
trigger/grip creating and moving shapes, sticks/buttons, recenter, haptics,
and whether the low-memory warning appears (it uses the new PSS answer).
