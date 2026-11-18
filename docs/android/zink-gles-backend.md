# Zink on KosmicKrisp as Klepton's GLES backend — scope

Status: phase 1 done, 2026-11-18 (Mesa builds and passes the probe). Nothing is wired
into Klepton yet.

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
  `KL_GLFB_BACKEND=zink`, keeping ANGLE as the default.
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
2. **Klepton backend switch, offscreen.** `KL_GLFB_BACKEND=zink`: display,
   context, capability forwarding; ANGLE-only paths gated off. Done when a GLES
   guest renders (e.g. the GLES fixture in `quest-gles-fixture.md`) and its
   frames can be read back. *Medium — the bulk of the work.*
3. **XR hand-off, route A.** Export entry point in Mesa, Metal blit in
   `gles_metal.m`. Done when VRFS shows an image in the headset. *Small–medium.*
4. **Present/video surfaces.** Replace the IOSurface pbuffer uses (window
   mirror, `kl_cvmtl` video). *Medium; not needed for VRFS's headset image.*
5. **Zero-copy (route B) and sync.** Import handle + shared-event or semaphore
   ordering instead of `glFinish`. *Medium; performance only.*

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
- **Upstreaming.** The surfaceless fix is upstreamable; the export entry point
  and the GLES override defaults are fork-specific.
