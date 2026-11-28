# Zink on KosmicKrisp as Klepton's GLES backend — scope

The opt-in [Monado-owned GLES foveation prototype](gles-monado-foveation.md)
combines the newer KK integration, shader disk cache and Zink interop branches.

Status, 2026-11-18: phases 1–3 working. VRFS and SourceVR (HL2) render on Zink
and their frames reach the swapchain. The user confirmed a successful VRFS run
with Zink, `QXR_ZINK_ZERO_COPY=1` and the `monado-clean-fblayout` client.

## Testing in the headset

Each command runs until the app quits. VRFS now saves the successful Zink,
zero-copy and compositor-flip client settings in its profile, so Threshold XR
can launch it directly. Zink is now the default GLES backend for Android
launches and new imports; SourceVR also uses it without overrides.

```sh
# VRFS: the saved profile selects Zink and the matching compositor-flip client
bin/threshold-run quest-30176fea-5938-4268-b393-c54300d6c138

# SourceVR (Half-Life 2): uses Zink by default
bin/threshold-run sourcevr
```

What to look at:

- **VRFS**: an image at all; then whether the menus respond and what is missing
  (Unity's texture-unit errors may drop some effects, see Risks).
- **SourceVR**: compare with an ANGLE run. The ANGLE patches in `android/angle/`
  fixed reverse-Z water (water vanishing, or distant water drawn in front of
  near geometry) and sRGB; check water and overall brightness in a level.
- **Both**: smoothness. Zink adds GLSL→SPIR-V→MSL translation. The default
  import route orders frames with a Metal shared event.

**Zero-copy (the default for Zink):** Monado's images are
imported into Zink instead of copied into, and frames are ordered on the GPU by
a Metal shared event instead of `glFinish`. Worth trying on both apps, with and
without, for smoothness; use `--env QXR_ZINK_ZERO_COPY=0` for the export/copy
fallback. To compare with ANGLE, pass `--env KL_GLFB_BACKEND=angle` and
`--env KL_ANGLE_DIR=$HOME/Code/chromium/src/out/angle-quest-host`.

**No copy at all (already configured for VRFS; for SourceVR also add
`--env XR_RUNTIME_JSON=$HOME/Code/alyx-native/build/monado-clean-fblayout/openxr_monado-dev.json`):**
a Monado client with `XR_FB_composition_layer_image_layout` on, so 2D swapchains
are flipped by the compositor instead of copied. Check first of all that the
picture is the right way up.

To capture what reaches the swapchain without the headset, add
`--env QXR_GLES_DUMP=<dir> --env QXR_GLES_DUMP_AT=200,800,1600`; it writes each
eye as a PPM at those release counts.

## Why

Klepton backs guest GLES with ANGLE on Metal (`KL_GLFB=1`, `kl_glfb.c`). ANGLE's
Metal backend tops out at **OpenGL ES 3.0** and refuses a 3.1 context. Klepton
tells guests ES 3.2, so titles that use 3.1 features fail silently.

VRFS (Unity 6000.3, GLES only) is the case that showed it. It allocates its eye
targets with `glTexStorage2DMultisample` (ES 3.1). ANGLE rejects the call, the
FBOs stay `INCOMPLETE_ATTACHMENT` (0x8CD6), and every swapchain image is zero:
the headset is black while audio plays. Unity's GPU skinning (compute) fails too.
Recent Unity Quest builds will mostly look like this.

## What the spike measured

A native arm64 build of the `workspace/kk-zink` Mesa fork (gallium `zink`, EGL
surfaceless, GLES), run over `build/kk-integration`'s KosmicKrisp ICD on an
Apple M5. Reproduce with:

```sh
android/zink/build.sh            # Mesa -> ~/Code/alyx-native/build/zink-gles-arm64
make -C android zink-probe       # tests/zink_gles_probe.c
android/zink/probe.sh            # PASS/FAIL; QXR_GLES=3.0 shows the failures
```

| | ANGLE (today) | Zink/KK, default | Zink/KK, `MESA_GLES_VERSION_OVERRIDE=3.2` |
|---|---|---|---|
| GLES version | 3.0 | **2.0** | 3.2 (3.1 also works) |
| `glTexStorage2DMultisample` FBO | rejected | — | complete |
| Compute dispatch (SSBO readback) | — | — | correct |
| `GL_OVR_multiview` / `multiview2` | absent | — | both exposed |
| `EXT_multisampled_render_to_texture` | — | — | exposed |
| Texture units (per stage / combined) | 32 / 32 (Klepton says 96) | — | 32 / 160 |
| `MAX_SAMPLES` | 4 | — | 8 |

Notes:

- **Default is ES 2.0** because ES 3.0 requires transform feedback, which Metal
  and so KK don't have; geometry and tessellation shaders are missing too. The
  override is the same move the fork already makes for desktop GL (commit
  `7dd363ca` warns when an override exposes missing GS/TF). Titles that really
  use transform feedback or geometry shaders will misrender; Unity Quest content
  rarely does.
- KK lacks `EXT_custom_border_color`; Zink warns. `MESA_KK_EXPERIMENTAL=custom_border`
  (as in `zink-wine/wine-zink.zsh`) is the existing workaround.
- Multiview means Unity's Single Pass Instanced works as built, so the
  `vrfs-multipass` guest patch becomes unnecessary under Zink.

### Mesa changes needed to get there

1. **Surfaceless EGL without DRM.** Mesa only takes the no-device path with
   `LIBGL_ALWAYS_SOFTWARE=1`, which Zink reads as "pick a CPU Vulkan device"
   and fails. One-line fix in `src/egl/drivers/dri2/platform_surfaceless.c`:
   fall back to the device-less probe when Zink was requested
   (`MESA_LOADER_DRIVER_OVERRIDE=zink`). Fork commit `daaf36e8` on
   `claude/zink-kosmickrisp`.
2. Build: [`android/zink/build.sh`](../../android/zink/build.sh) (EGL surfaceless +
   GLES + Zink only; checks the fork has the fix). KosmicKrisp itself stays a
   separate build (it needs LLVM for CLC). The run-time environment a Klepton
   backend must set is in [`android/zink/probe.sh`](../../android/zink/probe.sh).

## What has to change

### 1. Klepton's GL layer (`runtime/gfx/kl_glfb.c`, `kl_egl.c`)

`kl_glfb.c` already `dlopen`s `libEGL`/`libGLESv2` from a directory and resolves
~208 entry points by name, and Mesa ships libraries with the same names. Most of
the layer carries over. The ANGLE-specific parts:

- **Display creation**: `eglGetPlatformDisplayEXT(EGL_PLATFORM_ANGLE_ANGLE, … METAL)`
  → `EGL_PLATFORM_SURFACELESS_MESA`, explicit ES 3.x context attributes, and
  the Mesa environment (`MESA_LOADER_DRIVER_OVERRIDE`, `MESA_GLES_VERSION_OVERRIDE`,
  `LIBGL_DRIVERS_PATH`, `VK_DRIVER_FILES`). Select with something like
  `KL_GLFB_BACKEND=zink`, now the default for Threshold XR Android launches.
- **IOSurface pbuffers** (`EGL_IOSURFACE_ANGLE`, used for the window/present
  surface and video frames): Mesa has no equivalent. Replace with an FBO over a
  texture imported from (or exported as) a Metal texture — see §2.
- **Metal texture import** (`EGL_METAL_TEXTURE_ANGLE`, 7 sites) and
  **`kl_glfb_mtl_device()`** (`EGL_METAL_DEVICE_ANGLE`).
- **Shared-event syncs** (`EGL_SYNC_METAL_SHARED_EVENT_ANGLE`).
- **Capability table** in `kl_egl.c` (`g_gl_int`, the extension list and
  `klgl_want_multiview()`): it is tuned to ANGLE's limits and hides multiview.
  Under Zink it should forward Mesa's real answers.
- The ANGLE-specific workarounds in `kl_glfb.c` (MSAA render-to-texture
  downgrade, read-attachment fixes and so on) should be gated to the ANGLE
  backend, then re-checked one by one.

### 2. Getting frames to Monado (`android/gles_metal.m`)

Today `gles_metal.m` imports Monado's swapchain `MTLTexture`s into ANGLE with
`EGL_METAL_TEXTURE_ANGLE` and orders the release with a Metal shared event.
KosmicKrisp supports both directions of `VK_EXT_metal_objects`
(`kk_metal_objects.c`: import/export Metal textures, IOSurfaces, shared events),
so there are two routes:

- **A. Export and copy (smallest).** The guest renders into ordinary Zink
  textures; Klepton gets each one's `MTLTexture` through the fork's existing
  export (`WINSYS_HANDLE_TYPE_METAL_TEXTURE`, commit `b598022b`, today reachable
  only from WGL via `wglExportMetalTextureMWXR` from commit `6512fad4`), and
  `gles_metal.m` does a Metal blit into Monado's image on release. This is the
  copy mode it already has. Needs: an EGL/GL entry point to the export (a small
  `eglExportMetalTextureMESA`-style function, mirroring the WGL one), and
  `glFinish` at release to begin with.
- **B. Zero-copy import (later).** Add an import handle to Zink's
  `resource_from_handle` (KK already accepts `VkImportMetalTextureInfoEXT`) and
  an EGL image target for it, mirroring ANGLE's `EGL_METAL_TEXTURE_ANGLE`. Saves
  one blit per eye per frame.

Either way, check that KK's `MTLDevice` is Monado's (the existing
`registryID` check in `runtime_device()`).

### 3. threshold-runtime

- Profile/importer: a `zink` GLES backend option for imported Unity apps (Mesa
  build dir as a component, the Mesa environment above), instead of the ANGLE
  settings added for VRFS.
- `vrfs-multipass` becomes unnecessary under Zink; keep it for the ANGLE path.

## Phases

1. **Mesa EGL/GLES build in tree.** ✅ Surfaceless fix committed to the fork;
   `zink/build.sh`, `make zink-probe` and `zink/probe.sh` added; the probe passes
   from that build. Not yet a launch-stack component — that comes with phase 2,
   when Klepton needs it at run time.
2. **Klepton backend switch.** ✅ `KL_GLFB_BACKEND=zink` + `KL_ZINK_DIR` in
   `kl_glfb.c`: Mesa's libraries, the Mesa environment (overridable), a
   surfaceless display and an ES 3.2 context at every creation site. Queries
   (`glGetString*`, `glGet*v`) go to Mesa, and a thread with no current context
   briefly binds a shared query context, since Unity reads them before making
   one current. The ES 3.0 base-vertex workarounds go straight to the core calls.
   The GLSL rewrite (`klfb_rewrite_glsl`: `#version 3xx es` → `300 es`, dropping
   `binding =` and uniform `location =`) is skipped under Zink: it existed for
   ANGLE's ES 3.0, and under Zink it turned Unity's ES 3.1 GPU-skinning compute
   shaders into invalid 3.0 ones, so skinned meshes (VRFS's balls) were not
   drawn. Without it VRFS has no shader compile failures, no skinning errors and
   no "Invalid texture unit" errors (the stripped bindings were behind those).
   Still ANGLE-only and not yet reviewed under Zink: the IOSurface "flat"
   surface (skipped), the program-interface translation, and the rest of the
   ANGLE workarounds.
3. **XR hand-off, route A.** ✅ Mesa: `eglExportMetalTextureMESA` (fork),
   mirroring the WGL export. `kl_glfb_mtl_device()` reports KosmicKrisp's device
   from an exported texture. `gles_metal.m` under Zink owns 2D GL slices, exports
   their MTLTextures, and at release does the usual flipping GL blit into the
   slice, `glFinish`, then a Metal blit into the runtime image on the session's
   queue. Array swapchains (SourceVR's multiview stereo) get one exported 2D slice
   per layer, each blitted into its layer. VRFS's swapchain shows its "Choose
   position" screen; SourceVR's shows the HL2 menu scene in correct stereo,
   matching ANGLE.
4. **Present/video surfaces.** Replace the IOSurface pbuffer uses (window
   mirror, `kl_cvmtl` video). *Medium; not needed for VRFS's headset image.*
5. **Zero-copy (route B) and sync.** The default Zink route;
   `QXR_ZINK_ZERO_COPY=0` selects route A. Mesa (fork): `EGL_METAL_TEXTURE_ANGLE` image import, the
   same target and slice attribute as ANGLE, so `gles_metal.m`'s ANGLE import
   path runs unchanged (Zink `resource_from_handle` for
   `WINSYS_HANDLE_TYPE_METAL_TEXTURE` → `VkImportMetalTextureInfoEXT`, through a
   one-slice 2D-array view, which is how KosmicKrisp lays out Zink's colour
   images); and `eglSignalMetalSharedEventMESA`, a timeline semaphore over an
   `MTLSharedEvent` signalled after the frame (a new gallium
   `create_fence_metal_shared_event` + `fence_server_signal`). `gles_metal.m`
   then imports the runtime images, keeps one GL blit to flip, and replaces
   `glFinish` with the event wait the ANGLE path uses. The probe covers both
   (2D and array-slice import, read back on Metal, one of them ordered by the
   event). VRFS and SourceVR run with it.

   **What's left of the copy:** the flipping GL blit. Monado has the standard
   way to flip instead (`XR_FB_composition_layer_image_layout`, already handled
   in `oxr_session_frame_end.c`), but it is off in this build
   (`XRT_FEATURE_OPENXR_LAYER_FB_IMAGE_LAYOUT`, CMake default OFF). With it on,
   the guest could render straight into the imported image and the bridge would
   chain the vertical-flip bit onto those layers. That path is now in place:
   `bridge.c` enables the extension on the host when it is offered and the app
   uses GLES, and with `QXR_ZINK_ZERO_COPY=1` a 2D swapchain becomes "direct"
   (no copy; `gles_metal.m`'s `end_frame` adds `XrCompositionLayerImageLayoutFB`
   to its projection and quad layers). Array swapchains keep the one blit, since
   the import yields 2D textures. The compositor applies `flip_y` in
   `comp_render_gfx.c` and `comp_render_cs.c`.

   Monado only exposes the extension in its OpenXR client library, so no service
   change is needed: a client built from the installed commit
   (`macos-upstream-clean`, `v25.1.0-2715-g0a78d70db`) with the option on pairs
   with the installed service. One is built (not installed) in
   `~/Code/alyx-native/build/monado-clean-fblayout`, from `build/arm64`'s options
   plus `-DXRT_FEATURE_OPENXR_LAYER_FB_IMAGE_LAYOUT=ON`
   (`cmake --build … --target openxr_monado`). Use it for one run with
   `--env XR_RUNTIME_JSON=$HOME/Code/alyx-native/build/monado-clean-fblayout/openxr_monado-dev.json`.
   VRFS then runs fully direct (no copy); SourceVR's stereo array keeps one blit
   and its 2D swapchains go direct. Whether the picture is the right way up is
   only visible in the headset.

## Risks

- **Correctness behind the override.** ES 3.1/3.2 is reported without transform
  feedback or geometry shaders; anything that uses them misrenders without an
  error. Worth a CTS-style smoke run of the features Unity uses.
- **Performance.** GLSL → SPIR-V → MSL through Zink and KK, plus a blit per eye
  in route A. Unknown until phase 3; KK is newer than ANGLE's Metal backend.
- **Two GPU stacks in one process.** Klepton's Vulkan path already loads a
  Vulkan loader for Vulkan guests; Zink loads one too. Probably fine (same
  loader), to verify.
- **Klepton's ANGLE workarounds** were built against ANGLE's behaviour. Some
  will be wrong under Zink and need to be found one at a time.
- **Unity's texture-unit cap (ANGLE).** On ANGLE, VRFS logs "Invalid texture
  unit" for sampler units 39–48; Klepton's cap poke skips it because it misreads
  the Unity version. Gone under Zink once the GLSL rewrite was turned off there.
- **Upstreaming.** The surfaceless fix is upstreamable; the export entry point
  and the GLES override defaults are fork-specific.
