# SourceVR (Half-Life 2) on macOS through quest-host

Status (3 November 2026): SourceVR 0.1.28 runs Half-Life 2 on PS VR2 at
90 fps (1000×1020 per eye, 50 % scale). It shows the 3D main menu and the
first-run VR setup wizard, and the user worked through the wizard with the Sense
controllers. The user has since verified gameplay. The RGB upload workaround
below restores coloured hands and the menu sky offscreen. The native sRGB
controls described below now restore save-thumbnail colours offscreen with 4x
MSAA. Headset verification of the colour fixes and audio verification remain pending.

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
12694556), the recommended `steam_legacy` branch.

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
| `QXR_GL_RGB_UPLOAD_FIX=0` | Disables the RGB allocation/upload completion workaround, which is enabled by default for SourceVR |
| `QXR_INJECT_RECENTER=<s>` | Injects the PS VR2's `poseValid=false` LOCAL change |
| `QXR_FAKE_FOV=psvr2` | PS VR2 per-eye angles |
| `QXR_GL_DEPTH_CLAMP=1` | Depth clamp in guest contexts |
| `QXR_LAUNCH_ARGS` | Writes SourceVR's `launch_args.txt` (e.g. `+map d1_trainstation_02`) |
| `--remote-devices` | Idle Monado test controllers, so hands are drawn |
| `QXR_GL_LIST_EXTENSIONS=1` | Prints ANGLE's exposed and requestable extensions |
| `QXR_GL_UPLOAD_LOG=1` | One line per 2D/cube texture definition or sub-upload: bound texture, level, formats, region, whether pixels came with the call |
| `QXR_GL_FORCE_BASE_MIP=1` | Drops mipmapped minification so draws sample level 0, approximating headset resolution in a 640x720 offscreen run |
| `QXR_CAPTURE_DIR=<dir>` | On-demand capture for headset runs: `touch <dir>/go` starts a burst; after `QXR_CAPTURE_DELAY` frames (900) it saves `QXR_CAPTURE_COUNT` frames (60), one every `QXR_CAPTURE_EVERY` (45), each as `captureNNN-draws.txt` (every draw: program, framebuffer, buffers, textures 0–3) plus the eye images |
| `QXR_CAPTURE_DETAIL=1` | With `QXR_CAPTURE_DIR`: each draw also lists its GL error, colour/depth attachments (with array layer), depth-test state and textures on units 4–15; framebuffer binds, attachment changes, blits, clears and invalidations are listed between draws. `QXR_CAPTURE_HOOKS=<names>` limits which of those calls are hooked |
| `QXR_GL_SPLIT_UPLOADS=1` | Experiment: the RGB allocate → `glFinish` → upload split applied to every client-memory 2D/cube definition, compressed included, plus a wait before the first sub-upload after a storage-only definition. Prints a count at exit |

Still open:

- **Black sky (historical investigation; workaround below).** Lost at map load in about 4 of 10 offscreen runs, and in every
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
- **Black gloves in game (workaround below).** Reproduced offscreen
  (`+map d1_trainstation_02 --remote-devices`). Unchanged with the extension
  list off, the RGB8 fix off, the Anniversary shader override off, or every
  hand/glove material in the VR layers replaced by `UnlitGeneric`. So the black
  surface is probably not those materials; the draw call needs identifying.
  The glove texture's alpha (the `$blendTintByBaseAlpha` mask) is mostly 0.
  Subsequent draw traces and a controlled shader experiment locate a black
  detail-texture multiplier; see below. Material replacement alone did not
  isolate the actual shader inputs.
- **Washed-out Breen screens.** ANGLE's Metal backend has neither
  `GL_EXT_sRGB_write_control` nor `GL_EXT_texture_sRGB_decode` (none are held
  back as requestable), so ToGL stays on its software gamma path. Double gamma
  on render-to-texture monitors is a hypothesis. The 3 November thumbnail
  investigation below confirms duplicate encoding in a UI pass, but does not
  yet establish the full monitor pipeline.

### Hand detail multiplier experiment (2 November 2026)

The earlier `sourcevr-glove-{tex,light,detail}-dump/hands.png` captures show
coloured hands with base-texture output, lit hands with vertex-light output,
and black hands with detail-texture output. In
`runs/sourcevr-glove-trace9/client.txt`, draw 141 (program 2085, 46,008 indices)
turns the sampled pixel from `(172,157,125,120)` to `(0,0,0,26)`. Its fragment
label is `vertexlit_and_unlit_generic_ps20b ps-index 30 ps-combo 0`.
The shader's detail multiplier simplifies to
`1 + pc[4].w * (2 * detail.rgb * pc[10].rgb - 1)`.
Both constants are 1 in this trace, and the unit-2 texture (710) reads entirely
black with no readback error, so this multiplier is zero.

`QXR_GL_SHADER_DEBUG` now supports `neutral-detail`: replace only the matching
shader's `r1 = texture( sampler2, oT1.xy );` with `r1 = vec4(0.5);`, preserving
the rest of its lighting, fog and output code. This is an opt-in diagnostic
workaround, not a general detail-texture fix:

```sh
QXR_GL_SHADER_DEBUG='vertexlit_and_unlit_generic_ps20b ps-index 30:neutral-detail' \
  python3 quest-host/run-headset.py --pin quest-host/sourcevr-0.1.28.json \
  --app-root workspace/quest-apps/sourcevr-hl2 --duration 180 --scale 50
```

Offscreen run `runs/sourcevr-detail-neutral-3` restores coloured hands in
`d1_trainstation_02`, with all nine startup checks passing. Both eyes were
captured at releases 600, 1200 and 1800 in
`runs/sourcevr-detail-neutral-3-dump`; `neutral.png` is the left eye at release
1800. Settings: 40 seconds, `--remote-devices`, `--scale 32` (204x230 per eye),
and `QXR_LAUNCH_ARGS='+map d1_trainstation_02'`. The matched control run
`runs/sourcevr-detail-control` uses the same settings with the shader override
unset, passes all nine startup checks, and reproduces black hands. Compare
the same release (1200) in
`runs/sourcevr-detail-control-dump/control.png` and
`runs/sourcevr-detail-neutral-3-dump/neutral-matched.png`: the sleeves and scene
remain coloured in both, and only the neutral-detail run restores the hands.
`make -C quest-host check` also passes with the new diagnostic mode.
The previous neutral run
(`sourcevr-detail-neutral-2`) applied the patch but missed its image capture.
Create the `QXR_GLES_DUMP` directory before launching; the writer does not
create it.

This identifies the term that blackens the hands. The material-selection trace
below subsequently verifies the material, combo and sampler assignment, and
narrows the problem to texture upload/storage. This workaround can also
disable legitimate detail in other materials sharing the same shader variant.
It has not been verified on the headset and does not establish a sky fix.

Readback caveat: the old trace reports `0x502` for texture-level queries in
this ES context and `0x506` for some texture framebuffer reads. Those failed
reads cannot establish that a texture is black. The unit-2 read above succeeds.

### Hand material and shader-selection trace (2 November 2026)

The visible hands are the **`models/player/player_alt` donor hands**, grafted
from `hl2vr/models/player_alt.mdl` onto the HLA body. They do not use the HLA
hand/glove materials inspected in the earlier investigation. The decisive
material is:

```
overlay/hl2/belowcustom/materials/models/player/player_alt.vmt
```

That override explicitly sets `$detail` to `models/player/player_alt_seamfix`,
with scale 1, blend mode 0 and blend factor 1. It has no bump map or Phong
setting. The lower-priority original `hl2vr/materials/models/player/player_alt.vmt`
does request Phong, but it is not the material that wins the search path.
The earlier statement that the hand material has no detail texture therefore
described the wrong hand material.

Opt-in diagnostic `QXR_SOURCEVR_SHADER_PROBE=1` observes the pinned guest
`libstdshader_dx9.so` factory and private copies of its generic-shader vtables.
It logs material parameter init, texture init, fallback, shader-source labels,
and the 46,008-index hand draw. It changes no material values. The probe also
reports successful shader-file opens and their VCS headers. For queued draw
parameter arrays it additionally matches the base-texture name; material-array
addresses can be reused, so names are refreshed on every init. Only enable this
for the pinned SourceVR build: the diagnostic uses its C++ virtual interfaces.

`runs/sourcevr-shader-selection-5/client.txt` establishes:

- The successful material open is the `belowcustom` override above.
- The actual material retains `$DETAIL=...player_alt_seamfix`, has undefined
  `$BUMPMAP`, and defaults `$PHONG` to 0. No fallback is returned.
- The hand draw uses program 2085, `vertexlit_and_unlit_generic_ps20b`, static
  index 30 and dynamic combo 0. `sampler0` is unit 0 / texture 709;
  `sampler2` is unit 2 / texture 710. This directly connects the earlier black
  pixel draw to the donor material.
- The retail generic VCS has six dynamic combos. Static index 30 selects
  static record 5; decoding that record's dynamic combo 0 shows texture reads
  from sampler registers 2 and 0, consistent with the material's detail setting.
  This is not evidence of an incorrect shader combination.
- The seam-fix VTF exactly matches its APK overlay manifest SHA-256
  (`daf583a74857de533790731aa988d0eb7fdf6841e65bcf8f2967627e8f153d1d`).
  It is VTF 7.1, BGR888, 2048x2048 with 12 mip levels. Its base-mip bytes range
  from 80 to 203, with channel means near 127: the asset is not black.
- `QXR_GL_UPLOAD_PROBE=1 QXR_GL_UPLOAD_DATA=1` shows the level-0 upload for
  texture 710 uses `GL_RGB / GL_UNSIGNED_BYTE`, no unpack buffer, and begins
  with twelve bytes of 127. Nonzero data reaches the GL upload boundary. The
  earlier GPU readback reported black. The follow-up below adds readback
  controls and demonstrates why that observation alone cannot establish when
  the pixels are lost.

An inspectable summary is saved in
`runs/sourcevr-shader-selection-5/hand-shader-audit.json`. The run passes all
nine startup checks; `make -C quest-host check` passes after the probe changes.
The first diagnostic run's direct `IMaterialVar` layout reads were incorrect;
the final probe uses the virtual string accessor instead. Use run 5 as the
authoritative trace.

**Conclusion:** the visible hand failure is not explained by missing Phong or
bump support. Its selected plain/detail shader matches the winning material.
The follow-up below isolates a required GPU completion barrier and adds a
SourceVR compatibility workaround. The sky was not traced by this material probe.

### RGB allocation/upload completion workaround (2 November 2026)

Enabled by default for `KL_TARGET=sourcevr`, in `gl_caps.c`. For client-memory
2D `GL_RGB / GL_UNSIGNED_BYTE` uploads into RGB8, sRGB8 or unsized RGB storage:

1. Define the requested mip's storage with `glTexImage2D(..., NULL)`.
2. Call ANGLE's real `glFinish` to complete pending initialization.
3. Upload the **original pixels** with ANGLE's real `glTexSubImage2D`.

This preserves the material, shader, texture data and mip levels. It does not
use the earlier neutral-detail shader patch or a texture-ID-specific replay.
Other guests keep their original path unless `QXR_GL_RGB_UPLOAD_FIX=1` is
explicitly set. `QXR_GL_RGB_UPLOAD_FIX=0` disables the workaround for comparison.
PBO uploads, immutable textures, invalid dimensions and other formats stay on
the original path. The completion waits occur during affected image definitions;
there is no new per-draw wait. Loading can incur extra GPU synchronization.

The decisive A/B experiments were:

| Run | Outcome |
|---|---|
| `sourcevr-detail-reupload` | Replacing the detail pixels with grey on the draw thread restores hands without changing the shader |
| `sourcevr-original-reupload` | Replaying the cached **original** seam-fix pixels and all 12 mips also restores hands; initial upload and replay use the same thread and ANGLE context |
| `sourcevr-raw-subupload` | Repeating original data immediately through the direct sub-image entry point, without a completion barrier, leaves hands black |
| `sourcevr-split-upload` | Allocating, completing initialization, then uploading original pixels restores hands at 640x720 per eye |
| `sourcevr-split-nowait` | The same allocation/upload split **without `glFinish`** leaves hands black |
| `sourcevr-split-menu-long` | The finished 3D menu has a coloured sky with the completion workaround, captured at release 2400 |
| `sourcevr-rgb-fix-default` | Final host, no experimental switches: coloured hands at 640x720 per eye |
| `sourcevr-rgb-fix-disabled` | Same host with `QXR_GL_RGB_UPLOAD_FIX=0`: black hands return |
| `sourcevr-rgb-fix-menu-final` | Final default host: coloured menu sky again at release 2400 |

This is consistent with pending GPU texture initialization overwriting uploaded
data, but the precise ANGLE/driver defect has not been reduced outside the full
game. It is a verified host compatibility workaround, not a claimed upstream
ANGLE fix. The menu sky was previously intermittent offscreen, so the two
coloured captures are not proof of complete reliability; headset verification
remains required.

The small `tests/rgb_upload_native.c` control runs the same RGB8, RGBA8 and sRGB8
uploads directly on ANGLE and as an Android ELF through Klepton. It exercises
both mip orders, padded RGB rows, a pending render pass, and a filter transition.
Every mip is sampled, including a check that sRGB decoding is preserved. These
controls pass without reproducing the full game's failure. Build with
`make -C quest-host rgb-upload-fixtures`; run the guest fixture with
`QXR_GL_RGB_UPLOAD_FIX=1 KL_GLFB=1 KL_ANGLE_DIR=...` to exercise the workaround.
`QXR_RGB_STRESS=1` adds GPU work before each upload as an optional reduction aid.

Readback controls matter here: early scratch-FBO reads returned zeros even for
a newly uploaded constant colour. Later controls explicitly bound draw and read
framebuffers, set the read buffer, preserved pixel-pack state, and completed GPU
work; the known RGBA control then read correctly, and the detail texture could
read as grey. Such readbacks themselves change GPU ordering. The rendered A/B
captures above are stronger evidence than an isolated zero-valued readback.
The failed upload, RGBA-promotion, fixed-UV, scratch-readback and replay
experiments are archived locally in
`runs/sourcevr-upload-investigation/gl_caps-experiments.c`; those experimental
paths are absent from the normal host build.

Final validation: `make -C quest-host check`, all 22 Python tests, the native
RGB control under GPU load, and the Android RGB fixture with the workaround
enabled pass. Both GLES stereo fixtures (array and separate-eye layouts) pass
their 80-frame colour/orientation checks. The final SourceVR game/control/menu
runs each pass all nine startup checks. Review captures:

- `runs/sourcevr-rgb-fix-default-dump/hands.png`
- `runs/sourcevr-rgb-fix-disabled-dump/hands.png`
- `runs/sourcevr-rgb-fix-menu-final-dump/menu.png`

Run SourceVR normally to use the rebuilt host; the earlier
`QXR_GL_SHADER_DEBUG=...:neutral-detail` setting is no longer needed.

### Missing canal water (3 November 2026)

In `d1_canals_01` (save `half-life-009`) the water drew as a flat white sheet
with crates floating over it, on the headset and offscreen. Draw traces at a
water pixel (`QXR_GL_DRAW_TRACE`, which now also prints the pixel before each
draw, blend/depth/mask state, viewport and depth range, all `pc[]` constants
and, with `QXR_GL_TRACE_VERTEX=1`, vertex shaders) showed:

- The reflection and refraction passes rendered normally.
- The `water_ps20b` draw left the main view unchanged, with blending off, full
  colour mask and `alpha_ref` 0. The white was the main view's clear colour.
- It was the only main-view draw with `glDepthRangef(1, 0)`. `libtogl` enables
  reverse-Z with `glClipControlEXT(LOWER_LEFT, ZERO_TO_ONE)`.

ANGLE's Metal backend handles `near > far` by swapping the viewport range and
negating `gl_Position.z`. That is right for GL's -1..1 clip depth, which ANGLE
then remaps with `0.5 * (z + w)`. With `ZERO_TO_ONE` the remap is skipped, so
depth stayed negative and Metal clipped every water primitive.
[`angle/msl-zero-to-one-depth-invert.patch`](../quest-host/angle/msl-zero-to-one-depth-invert.patch)
adds `w` in that case (`z' = w - z`, i.e. depth `1 - z/w`).
[`angle/build.sh`](../quest-host/angle/build.sh) applies it before building.
Offscreen, the water now renders with reflections and the crates sit in it
(`runs/water-capture-fixed`); before: `runs/water-capture`.

The subsequent headset report exposes a remaining occlusion failure: a narrow
water band crosses nearby concrete. This reproduces offscreen from the newer
`half-life-010` save in `d1_canals_02`, using a private copy of the user state
(`runs/water-occlusion-app`). The release-1800 and release-2400 images in
`runs/water-occlusion-dump` show it with realized 4x MSAA. A separate run with
`+hlvr_msaa 0` still shows the band (`runs/water-occlusion-nomsaa-dump`).
Thus disabling MSAA is not a remedy.

The full draw trace (`runs/water-occlusion-alltrace/client.txt`) shows water
drawing before the main world geometry. Water uses depth range `(1, 0)` and
the world returns to `(0, 1)`; both use zero-to-one clipping and GEQUAL depth
comparison. The later world draws leave the selected band pixel unchanged.
The opt-in trace now supports `QXR_GL_TRACE_ALL=1` to include unchanged draws,
and reports clip-depth mode, polygon offset and projection rows `vc[4..7]`.
The exact reason the later geometry does not occlude water remains unresolved.

A standalone native Metal probe (`runs/water-depth-probe.c`) passed 32 numeric
checks for depth values and foreground occlusion across both clip-depth modes,
both depth-range directions, partial ranges, and single-sample/4x MSAA targets.
This verifies the simple depth conversion, not the game's complete sequence.
The `-noreversez` comparison removes the visible band but also changes nearby
geometry visibility (`runs/water-occlusion-noreverse-dump`), so it has not been
adopted as a normal-launch workaround. The original water visibility fix is
therefore not a complete water-rendering fix; headset occlusion remains open.

Resolved the same evening. The water shader's depth row is `w - z_world`, so
with `glDepthRangef(1, 0)` its window depth equals the world's `z_world / w`
exactly; the depth math was never the difference. ANGLE's Metal
`ContextMtl::updateViewport` rebuilt the Metal viewport from the raw near/far
values without the swap `updateDepthRange` makes for `near > far`. Whenever the
viewport or framebuffer changed while the water's inverted range was current,
Metal kept the range reversed while the vertex shader also inverted depth.
Depth was inverted twice, putting distant water (and other draws in that
state) in front of everything. A trace with depth clamp now reported
(`QXR_GL_TRACE_ALL=1`, band pixel 400,332) showed the band pixel written by a
192-index water draw over an earlier water draw, with no depth clamp.
[`angle/metal-inverted-depth-viewport.patch`](../quest-host/angle/metal-inverted-depth-viewport.patch)
applies the swap in `updateViewport` as well. It is independent of clip-depth
mode, so it also applies to -1..1 GL clipping.

Offscreen from `half-life-010`, the band is gone
(`runs/water-band-fixed-img`; before: `runs/water-band-dump-img`). Where the
plank is in view (release 900), it now hides the water behind it. The later
frames match the earlier `-noreverse` comparison, so that comparison showed the
correct scene rather than a visibility change. The private copy
`runs/water-occlusion-app` has its own launch arguments
(`+hlvr_msaa 4 +load half-life-010`), which take precedence over
`QXR_LAUNCH_ARGS`. Not yet checked on the headset.

### Washed-out save thumbnails (3 November 2026)

The user also reports overly bright save thumbnails, with the same washed-out
appearance as Breen's video. Their normal headset settings are full render
scale with MSAA enabled. Colour controls below use a copied private save and
configuration, 640x720 simulated eye images, and realized 4x MSAA. They do not
reproduce full-scale headset dimensions or validate the intermittent Alyx/body
and black-building failures.

`sourcevr-gamma-menu` opens `half-life-007` and then the Load Game dialog through
`vr_dev_script`. Its release-900 capture visibly reproduces the washed-out
thumbnail. The original `half-life-007.tga` has substantially darker detail.
The installed private save and configuration are untouched.

`sourcevr-gamma-thumbnail-trace` isolates the actual thumbnail texture, rather
than relying on the trace pixel falling inside the small thumbnail:

- Texture 1679 is defined as `GL_RGBA8`, 256x128, then receives the 180x100 save
  image through an RGBA sub-upload.
- Its draw uses program 356, `vertexlit_and_unlit_generic_ps20b`, static index
  384, dynamic combo 0.
- `flSRGBWrite` is 1. The shader suffix applies a power of approximately 1/2.2
  to its RGB output. Alpha is not transformed by that suffix.
- ANGLE reports framebuffer 14's colour attachment encoding as `GL_SRGB`
  (`0x8c40`), with no query error. Native framebuffer encoding therefore follows
  the software encoding in this pass.

This establishes a duplicate-encoding path in the thumbnail draw. It is not
proof that this pass is the only problem: the thumbnail enters through a linear
texture, and the menu is subsequently composited into the eye images.

Controlled shader experiments:

| Run | Control | Outcome |
|---|---|---|
| `sourcevr-gamma-menu` | Normal shaders | Washed-out thumbnail reproduced |
| `sourcevr-gamma-menu-nosuffix` | `QXR_GL_SHADER_DEBUG=ps-file:no-gamma` | Much less thumbnail washout, but world brightness changes substantially; global bypass is not a validated fix |
| `sourcevr-gamma-menu-ui-only` | `QXR_GL_SHADER_DEBUG='vertexlit_and_unlit_generic_ps20b ps-index 384 :no-gamma'` | The matched shader is patched, but the thumbnail remains too bright; changing this pass alone is insufficient |

The new `:no-gamma` shader-debug mode only removes the translated software
gamma suffix when explicitly requested for a matching label. It leaves the
shader's other operations and alpha output intact. No normal rendering default
has been changed. `QXR_GL_TRACE_TEXTURE=<unit-0 texture name>` is likewise an
opt-in diagnostic: it retains that texture's draw records even when the selected
trace pixel lies outside the primitive. Texture/program numbers above identify
these runs, not stable assets or production workaround selectors.

The trace now records framebuffer colour encoding and attempts texture internal
format queries. On this ES 3.0 context, the latter return `GL_INVALID_OPERATION`;
use the upload log for the texture's format, not the zero-valued failed query.

`sourcevr-gamma-breen` additionally attempts a remote-camera control aimed at
the enabled Breen monitor in `d1_trainstation_01`. It reaches the scripted map
commands and passes startup validation, but the saved release-900 image is still
the black loading/menu frame. That capture is not evidence of Breen's rendered
colours. Its earlier draw trace also samples startup/loading work, so it must
not be presented as an isolated trace of the Breen monitor.

All four menu runs pass the nine startup checks, which do not validate pixel
correctness. The host builds, `make -C quest-host check` passes, and
`git diff --check` passes after the diagnostic changes. Remaining work is to
trace the monitor/compositing passes and validate a correction that preserves
the required encoding on linear render targets. Neither experimental bypass
should be enabled in the normal headset launch as a claimed gamma fix.

### Native ANGLE Metal sRGB controls (3 November 2026)

Implemented in [`metal-srgb-controls.patch`](../quest-host/angle/metal-srgb-controls.patch),
applied by [`angle/build.sh`](../quest-host/angle/build.sh):

- `GL_EXT_sRGB_write_control`: use linear aliases of sRGB framebuffer attachments
  when conversion is disabled. The render pipeline uses the alias's actual
  pixel format. Blits control source decoding as well as destination encoding;
  `ReadPixels` keeps its existing byte-read semantics.
- `GL_EXT_texture_sRGB_decode`: select an sRGB or linear texture view from the
  effective texture/sampler state. Sampler overrides, swizzles, base mip levels,
  arrays, cubes and compressed formats keep their storage and authored pixels.
  Statically used `texelFetch` forces decode as the extension requires.
- Mipmap generation honours the texture's decode setting for both input and
  output, including the 3D path.
- Explicit MSAA and implicit render-to-texture MSAA use matching render/resolve
  views. Metal prohibits views of memoryless textures, so implicit sRGB MSAA
  attachments use private backing instead. Other memoryless attachments remain
  unchanged. This can increase memory use for applications using implicit sRGB
  MSAA; SourceVR's tested application MSAA uses the explicit path.

Klepton's [`native-controls patch`](../quest-host/klepton-native-srgb-controls.patch)
queries ANGLE's real capabilities. It forwards framebuffer and texture controls
when implemented, retaining the old compatibility handling for older ANGLE
builds. The compositor-only workaround cannot substitute for correct intermediate
render targets.

SourceVR selects `ToGL sRGB write path: hardware` without a forced launch flag.
The shader-bypass experiments in the preceding section are unnecessary for this
path and remain disabled.

#### Font-atlas upload ordering

Enabling the native path exposed pink/corrupted glyphs in part of the load menu.
A controlled run with the existing all-format allocation/upload completion
experiment restored the glyphs. Splitting **uncompressed uploads only** also
restored them; the narrower sRGB-RGBA-definition-only and storage-only-to-subimage
barrier controls did not suffice individually.

Consequently, SourceVR with both native controls now defaults to the existing
allocation/completion/original-data split for client-memory uncompressed 2D/cube
definitions. Storage-only definitions also get a completion barrier before the
next 2D sub-upload in the same EGL context. Pending initialization follows the
context when it migrates between threads. Bookkeeping is bounded and protected
by a mutex. Compressed uploads retain their original path. PBO and immutable
storage exclusions remain in place. The waits occur at texture uploads, not at
draws; loading can incur additional synchronization.

This is a verified host compatibility workaround, not a claimed upstream fix
for ANGLE's separate texture-initialization defect. `QXR_GL_SPLIT_UPLOADS=0`
disables the expanded split for comparison. `QXR_GL_RGB_UPLOAD_FIX=0` disables
both the original RGB workaround and this automatic expansion. Other guests and
older ANGLE builds keep their previous defaults. The experimental values
`QXR_GL_SPLIT_UPLOADS=uncompressed`, `compressed`, and `1` isolate upload families
or split both, respectively.

#### Rebuilding and checking

The ANGLE patch applies to its clean pinned `feebf60fe0` checkout as well as
the working checkout with the existing mipmap/depth changes. It is idempotently
applied by the build helper. Apply the Klepton patch once (skip this step if
`git apply --reverse --check` already succeeds), then rebuild the host:

```sh
quest-host/angle/build.sh
git -C workspace/klepton-application-gaze apply \
  "$PWD/quest-host/klepton-native-srgb-controls.patch"
make -C quest-host srgb-controls-fixtures check
DYLD_LIBRARY_PATH="$HOME/Code/chromium/src/out/angle-quest-host" \
  build/quest-mvp/srgb-controls-native
KL_TARGET=sourcevr KL_GLFB=1 \
  KL_ANGLE_DIR="$HOME/Code/chromium/src/out/angle-quest-host" \
  build/quest-mvp/quest_host \
  --loader "$PWD/build/quest-mvp/mock-runtime.dylib" \
  --fixture "$PWD/build/quest-mvp/srgb-controls-guest.so"
```

The fixture in [`srgb_controls_native.c`](../quest-host/tests/srgb_controls_native.c)
checks numeric pixel values rather than visual brightness alone. Its 43 native
pixel checks pass with Metal API validation, at both 4x4 and 2040x2040 targets.
The Android ABI path's 40 applicable checks also pass at 2040x2040. Those include
explicit 4x MSAA with its realized sample count checked; implicit MSAA is tested
natively because Klepton retains its separate legacy implicit-MSAA downgrade.
Coverage includes encode/decode toggles, framebuffer rebinds, clear masks,
linear-space blending, alpha preservation, sampler overrides, `texelFetch`,
swizzles, array mip/layer views, cubes, DXT1 sRGB, 2D/3D mipmaps, and mutable
sub-uploads through cached views.

`sourcevr-native-srgb-default` uses the normal shaders and defaults, with a
copied private save/configuration. Its load-menu captures restore thumbnail
colours and readable glyphs, with realized 4x MSAA at 640x720 simulated eye
resolution. `sourcevr-native-srgb-breen` also reaches gameplay and captures the
Breen intro hologram at release 4200, with coloured face/shirt detail visible;
this is not an A/B verification of every Breen television. Full-scale headset
presentation and the reported television still require visual verification;
numeric full-size render-target tests do not
substitute for that. The earlier intermittent body/building failures remain
unverified by these colour controls. Both GLES stereo fixtures (array and
separate-eye layouts) pass their 80-frame colour/orientation checks; all 22
Python checks and the host ABI/bridge checks pass.

### Dark right eye with the flashlight on (5 November 2026)

Reported on the headset from `half-life-013` (`d1_canals_03`, flashlight on):
the left eye looked right and the right eye was dark. Offscreen from a private
copy of that save, layer 1 (right eye) averaged 0 while layer 0 averaged 33
(`runs/headlight-eyes-img`). With `+r_flashlightdepthtexture 0` both eyes
rendered (`runs/headlight-nodepth-img`), so the flashlight shadow map was the
trigger. The save's flashlight runs out of power about 58 s into a run, so
captures must start before that.

ANGLE Metal has no multiview, so `libtogl` renders each eye separately into
explicit 4x MSAA renderbuffers and resolves them into the swapchain array
layers. The right eye is rendered first. A detailed capture
(`QXR_CAPTURE_DETAIL=1`, `runs/headlight-capture4-dir`) showed:

1. The right eye's MSAA framebuffer is cleared, then the flashlight shadow map
   is drawn into its own framebuffer.
2. Switching targets makes `libtogl` store the right eye early: a colour-only
   blit and its resolve draw write the still-empty eye into layer 1.
3. It then continues that eye at 1x, in a framebuffer of layer 1 plus a
   shared depth texture. That texture is never cleared or resolved into for
   this eye; `libtogl` stores depth only for a SpaceWarp depth consumer
   (`depthConsumer=0` here). Scene draws are depth-tested against stale depth,
   so most of the eye is rejected.

The left eye has no shadow pass in the middle and stays in MSAA throughout.

quest-host now completes the store `libtogl` skips (`gl_caps.c`,
`QXR_GL_MSAA_DEPTH_STORE`, on for SourceVR by default, `=0` disables). After a
colour blit out of a multisampled framebuffer, if the guest binds a 1x
framebuffer with a depth texture, the first depth- or stencil-tested draw into
it is preceded by a depth/stencil resolve from that MSAA framebuffer. Rebinding
the MSAA framebuffer, or invalidating its depth, cancels it. Normal frames are
unaffected: the end-of-eye resolve draw has depth testing off.

Offscreen from `half-life-013`, both eyes now render with the flashlight and
its shadows, with the expected stereo offset (`runs/headlight-fixed-img`;
before: `runs/headlight-eyes-img`). `half-life-010` still renders the water
correctly in both eyes (`runs/water-band-recheck-img`). On the flashlight
frames the right eye continues at 1x, so it is not multisampled. Not yet
checked on the headset.

The capture's first `glBlitFramebuffer` hook broke the game's MSAA resolve:
the guest passes the 9th and 10th arguments in 8-byte AAPCS64 stack slots,
and Klepton's own wrapper expects that layout too. Both sides of the hook
therefore use 64-bit parameters, as Klepton's `kl_glfb.c` does.

### Repeated flashlight circles (5 November 2026)

After the dark-eye fix, the headset showed an extra patch of flashlight at the
inner edge of each eye (left eye on its right, right eye on its left), seen
from `half-life-015`. Offscreen the flashlight cookie repeated as a full grid
of circles in both eyes (`runs/headlight-spots-img`). A draw trace with wrap
modes (`quest-gl-draw-tex-wrap`, now covering units 0-15) showed the lit
surface shader sampling the cookie on unit 13 with `GL_REPEAT`.

Source clamps the flashlight cookie to a black border. `libtogl` maps that to
`GL_CLAMP_TO_BORDER` without checking for `GL_OES/EXT_texture_border_clamp`,
which ANGLE Metal does not expose, so ANGLE rejects the call and the texture
keeps `GL_REPEAT`. quest-host now substitutes `GL_CLAMP_TO_EDGE` for
`GL_CLAMP_TO_BORDER` in `glTexParameteri/f` and `glSamplerParameteri/f` when
ANGLE lacks border clamping (`QXR_GL_BORDER_CLAMP_FIX=0` disables). The cookie
has black edges, so this matches a black border; a border-clamped texture
whose edge texels are not the border colour would differ.

Offscreen from `half-life-015`, each eye now shows a single matching circle
(`runs/headlight-spots-fixed-img`). `half-life-010` still renders correctly
(`runs/water-band-recheck2-img`). Reported working on the headset the same
evening. Real border clamping in ANGLE Metal was considered and not pursued:
Metal offers only three border colours, and the cookie's black edges make
clamp-to-edge equivalent here.

## Not yet done

- **Controllers.** On simulated Monado, SourceVR bound only
  `oculus/touch_controller` and `khr/simple_controller`; Monado rejects the Meta
  Quest profiles' grip paths. On PS VR2, Sense works through the Touch profile,
  but individual buttons have not been checked one by one.
- **Audio.** It opens through Klepton's AAudio and plays silence at the menu.
- **SDL game controller init fails** (SDL's Android JNI is not initialised).
  Input comes through OpenXR, so this may not matter.
- **Headset verification** of native sRGB on Breen televisions/save thumbnails
  at full scale with MSAA, and of the RGB upload workaround for sky/hands.
- **Other games:** Episodes, Lost Coast and Portal (`--game`; Portal needs
  `--portal-content`).
- **Performance.** There is no multiview on ANGLE Metal (SourceVR renders each
  eye separately), and there is a GPU copy per swapchain release.
