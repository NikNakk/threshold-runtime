# SourceVR (Half-Life 2) on macOS through quest-host

Status (1 November 2026): SourceVR 0.1.28 runs Half-Life 2 on PS VR2 at
90 fps (1000×1020 per eye, 50 % scale). It shows the 3D main menu and the
first-run VR setup wizard, and the user worked through the wizard with the Sense
controllers. Offscreen on simulated Monado it holds 60 fps. Gameplay past the
menu and audio are not yet verified.

## What runs

SourceVR's Android ARM64 engine runs through Klepton's NativeActivity door.
Graphics use the GLES-over-`XR_KHR_metal_enable` adapter
([quest-gles-fixture.md](quest-gles-fixture.md)), with Klepton's ANGLE on Metal.
SourceVR's Java launcher is not run; quest-host reproduces what it prepares.

| Launcher step (from its bytecode) | Replacement |
|---|---|
| Bootstrap loads `sourcevr/v1/native/hl2.load` blobs straight from the APK | [`prepare-sourcevr.py`](../quest-host/prepare-sourcevr.py) extracts the 31 libraries under their real names; `liblauncher`'s `ANativeActivity_onCreate` is entered directly |
| `ProfileAssetStage` stages the overlay and VR layer manifests | The same manifests are staged into `data/sourcevr_runtime_data/v1`, each blob checked against its SHA-256 |
| Retail folders imported into `SourceVRPort/common` | Symlinks to the Mac Steam install (nothing copied, nothing modified) |
| `SharedContentMigration.ensurePrivateGameInfo` | The depot's `gameinfo.txt` copied into `SourceVRPort/user/<game>` |
| `AnniversaryShaderOverride` (installed `lightmappedgeneric_ps20b` dynamic combos > 0 and != 96) | The same VPK probe; adds `overlay/<game>/anniversary` to `EXTRAS_VPK_PATH`. Until 2 November this was inverted, so legacy content got the Anniversary shaders |
| `MainActivity.setupEngineEnvironment` | `quest-env`, which [`native_app.c`](../quest-host/native_app.c) loads before boot |

Content used: Half-Life 2 `steam_legacy` (PatchVersion 8491853; Steam build
12694556), not the recommended `steam_legacy`.

## quest-host changes this needed

- **Direct OpenXR imports:** `libvrxr` links 49 core commands directly from
  `libopenxr_loader.so`. [`core_trampolines.py`](../quest-host/core_trampolines.py)
  generates one trampoline per core 1.0 command from the Khronos registry. Each
  resolves through `qxr_get_proc` for the most recent live instance, so the
  GLES adapter and space tracing still apply. The ABI fixture now proves a
  direct import reaches the host mock.
- **Missing bionic imports:** [`libc_extra.c`](../quest-host/libc_extra.c)
  serves 19 imports Klepton lacked, through `kl_shim_override`:
  - wide-string helpers, `lround`, `isblank`, `asctime`;
  - FORTIFY `__fread_chk`/`__readlink_chk` and `statfs64`, routed to Klepton's
    base shims;
  - `gz*` on a Klepton-opened descriptor.

  `QXR_IMPORT_AUDIT=<names>` lists anything still unserved. For SourceVR, only
  10 unused `AInputQueue`/`AKeyEvent` imports remain.
- **GPU-private runtime images:** Monado's RGBA8 swapchain images are
  GPU-private, even single-layer ones; its IOSurface zero-copy path covers BGRA
  only. SourceVR calls `glReadPixels` on its overlay surfaces, which tripped
  ANGLE's CPU-access assertion. The adapter now gives the guest ANGLE-owned
  storage and blits at release whenever the runtime images are GPU-private.
  `QXR_GLES_COPY=0` restores zero-copy for comparison.
- **Native app mode:** `quest_host --native-app NAME ROOT --apk APK --userdata DIR`,
  run with `run-render.py --graphics gles --pin quest-host/sourcevr-0.1.28.json`.
  `check_native_app` reports which startup stages passed.
- **Image capture:** `QXR_GLES_DUMP=<dir> QXR_GLES_DUMP_AT=<n,...>` writes each
  layer of a copied swapchain at those release counts. `--scale` sets Monado's
  per-eye image size.

## Commands

```sh
python3 quest-host/prepare-sourcevr.py --apk workspace/quest-apks/SourceVR-0.1.28.apk \
  --output workspace/quest-apps/sourcevr-hl2 \
  --content "$HOME/Library/Application Support/Steam/steamapps/common/Half-Life 2"
python3 quest-host/run-render.py --graphics gles --pin quest-host/sourcevr-0.1.28.json \
  --app-root workspace/quest-apps/sourcevr-hl2 --apk workspace/quest-apks/SourceVR-0.1.28.apk \
  --app-seconds 90 --output runs/sourcevr-hl2-new
```

## Results

| Run | Outcome |
|---|---|
| `sourcevr-nocontent-1` | Stopped at the first direct OpenXR import (`xrGetInstanceProperties`) |
| `sourcevr-nocontent-2` | XR bootstrap completes (FOCUSED in about 190 ms); engine stops at the missing `hl2/gameinfo.txt`, as expected |
| `sourcevr-hl2-1`…`2` | Content linked, but there was no private `gameinfo.txt` (launcher step not yet reproduced) |
| `sourcevr-hl2-3` | Engine boots and mounts its layers; then `wcscat` was unresolved |
| `sourcevr-hl2-4` | Loads `background01` and opens the VR wizard; then ANGLE asserted on `glReadPixels` of a GPU-private overlay image |
| `sourcevr-hl2-5` | **All stages pass**: 90 s at ~60 fps, 2 layers, 3,852 non-black stereo samples |
| `sourcevr-hl2-6` (100 % scale, with dumps) | Passes; the left eye shows the menu over the City 17 plaza, and the quad shows "Step 1 of 16 – Dominant hand" |

The image dumps are in `runs/sourcevr-hl2-6-dump`. The sky renders black there,
which still needs investigating.

Regression checks after these changes all pass:

- the Vulkan array fixture;
- the GLES array and separate fixtures;
- Open Brush startup;
- `make check`;
- all 21 Python tests.

## PS VR2

`run-headset.py` accepts native pins (it adds `KL_GLFB`/`KL_ANGLE_DIR`):

```sh
python3 quest-host/run-headset.py --pin quest-host/sourcevr-0.1.28.json \
  --app-root workspace/quest-apps/sourcevr-hl2 --duration 180 --scale 50
```

| Run | Outcome |
|---|---|
| `sourcevr-psvr2-1` | The user reported the whole image **flipped vertically**. GL row 0 is the bottom; an imported Metal texture's row 0 is the top. The fixture's solid colours could not show this. |
| `sourcevr-psvr2-2` | Flip fixed in the adapter's copy (`glBlitFramebuffer` with the destination rows reversed). The user then reported the wizard's movement speed reading "1801137664%". Input itself worked: the log shows the cvar stepping 38 → 26. |
| `sourcevr-psvr2-3` | Wide formatters fixed. No faults; median 90 fps over 135 s of engine-owned frames; both Sense controllers tracked through the Oculus Touch profile; the wizard reached screen 15 of 16. Visual confirmation of the label is pending. |

The two bugs and their regression checks:

- **Vertical orientation.** The GLES fixture now requests `TRANSFER_SRC` and
  paints the top 8 rows of each eye white. `check_render.py` requires Monado's
  `vk-source` texel 0 (top-left as composited) to be white. The unflipped
  zero-copy path (`QXR_GLES_COPY=0`) fails this check, and the copy path passes.
  Zero-copy cannot flip, so it is a comparison option only.
- **Wide formatting.** Klepton forwards `vswprintf`/`swscanf` raw: an AAPCS64
  `va_list` read as Darwin's `char *` prints garbage. Klepton also stubs
  `swprintf` to an empty string. [`libc_extra.c`](../quest-host/libc_extra.c)
  and [`wide_va.S`](../quest-host/wide_va.S) narrow the wide format for
  Klepton's `kl_va_marshal` and call Darwin's wide functions. The ABI fixture
  checks `swprintf`, a guest-variadic `vswprintf` and `swscanf` (checks
  19–21); with `QXR_LIBC_EXTRAS=0` it fails at 19.

## Colour and missing-texture investigation (2 November 2026)

Fixed, in [`gl_caps.c`](../quest-host/gl_caps.c):

- **Extensions.** Klepton reports a fixed GL extension list, so SourceVR's ToGL
  used fallbacks a Quest never takes. quest-host now intercepts the guest's
  extension queries (including through `eglGetProcAddress`) and adds every
  extension ToGL probes for that the running ANGLE reports. Those are DXT1/3/5,
  sRGB DXT, `GL_EXT_clip_control`, base-vertex draws, `texture_norm16`,
  `discard_framebuffer`, `multisampled_render_to_texture` and
  `disjoint_timer_query`. Results:
  - Offscreen, the menu sky and bollards stopped rendering black.
  - The green/purple lighting tints, which appeared after the PS VR2's startup
    recenter, are gone. They were reproduced offscreen with
    `QXR_INJECT_RECENTER` and confirmed gone on the headset (`sourcevr-psvr2-7`).
  - `QXR_GL_EXTRA_EXTENSIONS` overrides the request list; `none` turns this off.
- **RGB8 uploads.** ToGL creates 18 `GL_RGB8` textures with RGBA bytes. ES 3
  rejects that (ANGLE: `GL_INVALID_OPERATION`, never shown to the guest,
  because Klepton's `glGetError` always answers `GL_NO_ERROR`). quest-host
  stores them as `GL_RGBA8` with alpha swizzled to 1, for both 2D and 3D
  textures. `QXR_GL_RGB8_FIX=0` disables this.

Diagnostics added (all off by default):

| Variable | Effect |
|---|---|
| `QXR_GL_UPLOAD_PROBE=1` | ANGLE's real error after each texture upload, a per-format census, shader compile/link status, and guest limit queries compared with ANGLE |
| `QXR_INJECT_RECENTER=<s>` | Injects the PS VR2's `poseValid=false` LOCAL change |
| `QXR_FAKE_FOV=psvr2` | PS VR2 per-eye angles |
| `QXR_GL_DEPTH_CLAMP=1` | Depth clamp in guest contexts |
| `QXR_LAUNCH_ARGS` | Writes SourceVR's `launch_args.txt` (e.g. `+map d1_trainstation_02`) |
| `--remote-devices` | Idle Monado test controllers, so hands are drawn |
| `QXR_GL_LIST_EXTENSIONS=1` | Prints ANGLE's exposed and requestable extensions |

Still open:

- **Black sky.** Lost at map load in about 4 of 10 offscreen runs, and in every
  headset run so far. Engine logs and draw counts are identical between good and
  black runs. Ruled out:
  - upload errors (none);
  - shader compile/link (2,013/53, no failures);
  - resolution;
  - PS VR2 field of view;
  - controllers;
  - the recenter;
  - Klepton's GL lock (`KL_GLFB_LOCK=1`);
  - depth clamp;
  - draw errors (`KL_GLFB_ERRPROBE`);
  - limit mismatches (none over-reported).
- **Black gloves in game.** Reproduced offscreen
  (`+map d1_trainstation_02 --remote-devices`). Unchanged with the extension
  list off, the RGB8 fix off, the Anniversary shader override off, or every
  hand/glove material in the VR layers replaced by `UnlitGeneric`. So the black
  surface is probably not those materials; the draw call needs identifying.
  The glove texture's alpha (the `$blendTintByBaseAlpha` mask) is mostly 0.
- **Washed-out Breen screens.** ANGLE's Metal backend has neither
  `GL_EXT_sRGB_write_control` nor `GL_EXT_texture_sRGB_decode` (none are held
  back as requestable), so ToGL stays on its software gamma path. Double gamma
  on render-to-texture monitors is the likely cause; not yet confirmed.

## Not yet done

- **Controllers.** On simulated Monado, SourceVR bound only
  `oculus/touch_controller` and `khr/simple_controller`; Monado rejects the Meta
  Quest profiles' grip paths. On PS VR2, Sense works through the Touch profile,
  but individual buttons have not been checked one by one.
- **Audio.** It opens through Klepton's AAudio and plays silence at the menu.
- **SDL game controller init fails** (SDL's Android JNI is not initialised).
  Input comes through OpenXR, so this may not matter.
- **Black sky.**
- **Other games:** Episodes, Lost Coast and Portal (`--game`; Portal needs
  `--portal-content`).
- **Performance.** There is no multiview on ANGLE Metal (SourceVR renders each
  eye separately), and there is a GPU copy per swapchain release.
