# Quest GLES fixture: Klepton ANGLE into Monado via XR_KHR_metal_enable

Status (1 November 2026): **passes offscreen** on simulated Monado, both
layouts, with exact composed stereo pixels. Not yet run on PS VR2, and no real
GLES app has run through it yet.

## Why

Android VR ports of Source games (SourceVR 0.1.28; Klepton's existing `hl2`
target, a different HL2 Quest port) render with OpenGL ES 3 through EGL and
enable `XR_KHR_opengl_es_enable`. quest-host previously offered only the Vulkan
bindings. Monado on macOS has no GLES binding, but it does implement
`XR_KHR_metal_enable`, which Chromium's WebXR path already uses with ANGLE.

SourceVR 0.1.28 facts, from its APK: `libvrxr.so` requires
`XR_KHR_opengl_es_enable` and the Android extensions (hand/body/performance
extensions are optional and disabled when missing). Rendering is ToGL
(`libtogl.so`, D3D9 to GLES 3). The game is a NativeActivity
(`libsourcevrbootstrap` → `liblauncher` `ANativeActivity_onCreate`) on SDL2.
The Java launcher handles Steam download and content import and can be skipped.
It uses `GL_OVR_multiview2` when present, otherwise renders each eye separately.

## Design

Guest side: unchanged Klepton. With `KL_GLFB=1`, Klepton's EGL is backed by
ANGLE's Metal backend (`kl_egl.c`, `kl_glfb.c`).

Host side ([`quest-host/gles_metal.m`](../quest-host/gles_metal.m), wired from
[`bridge.c`](../quest-host/bridge.c)):

- The guest sees `XR_KHR_opengl_es_enable` whenever the host runtime has
  `XR_KHR_metal_enable`. The host instance is created with the Metal extension
  instead. Only GLES instances get the adapter's entry points.
- `xrGetOpenGLESGraphicsRequirementsKHR` reports GLES 3.0–3.2, after checking
  that the runtime's required `MTLDevice` is ANGLE's (`registryID` match).
- `xrCreateSession` replaces the guest's `XrGraphicsBindingOpenGLESAndroidKHR`
  with `XrGraphicsBindingMetalKHR`, using a new queue on ANGLE's device.
- Formats: `GL_SRGB8_ALPHA8`, `GL_RGBA8` and `GL_RGBA16F` map to the matching
  Metal formats. Others are not offered.
- Images: each runtime `MTLTexture` slice is imported with
  `EGL_METAL_TEXTURE_ANGLE` into the guest's current ANGLE context.
  - Single-layer swapchains give the guest those textures directly, with no
    copy, but only when the runtime images are CPU-readable. Monado's RGBA8
    images are GPU-private, and guests that read their own images back (SourceVR
    does) then trip ANGLE's CPU-access assertion. Those swapchains therefore use
    the copy path below too; `QXR_GLES_COPY=0`/`1` forces either behaviour.
    The table's runs before `quest-gles-separate-4` used zero-copy.
  - ANGLE can only import one slice as a `GL_TEXTURE_2D`. So array swapchains
    give the guest an ANGLE-owned `GL_TEXTURE_2D_ARRAY`, and each layer is
    blitted into its runtime slice at release. Guest framebuffer bindings,
    scissor, rasterizer-discard and colour-mask state are restored.
- Ordering: Monado's Metal client releases by committing an empty command buffer
  on the application queue and waiting for it. At release, ANGLE signals a
  `MTLSharedEvent` (`EGL_SYNC_METAL_SHARED_EVENT_ANGLE` plus `glFlush`), and the
  application queue first encodes a wait on that value. There is no `glFinish`
  and no added CPU wait.

The adapter uses the ANGLE image that Klepton loaded (`RTLD_NOLOAD` in
`KL_ANGLE_DIR`). Klepton sources are not modified.

## ANGLE build

There was no usable ANGLE dylib on this machine:

- Klepton's vendored ANGLE (`make angle-debug`) was never fetched; it is a
  ~12 GB clone.
- Chromium links ANGLE statically, so `out/mac-webxr/libEGL.dylib` and
  `libGLESv2.dylib` are 16 KB stubs.

[`quest-host/angle/build.sh`](../quest-host/angle/build.sh) builds stock
ANGLE from the Chromium checkout into `out/angle-quest-host`, with
`use_static_angle=false` so the libraries are real and unsuffixed.

Xcode 27.2, installed 20 October, ships the Metal compiler as a separate
download (`xcodebuild -downloadComponent MetalToolchain`), and it is not
installed. `out/mac-webxr` compiled ANGLE's internal shaders on 4 October with
the earlier Xcode, and the shader source has not changed since 18 September.
The `metal`/`metallib` replay scripts in that directory serve those outputs
through ANGLE's `angle_metal_toolchain_dir` option. They refuse to run if the
source, `.air` or `.metallib` hashes differ. The resulting embedded shader
header is byte-identical to `mac-webxr`'s. With the toolchain installed, run
`QXR_ANGLE_SYSTEM_METAL=1 quest-host/angle/build.sh` instead.

This is stock ANGLE, without Klepton's `angle-patches/klepton.patch` (which
raises the Metal sampler limit from 16 to 32 for Unity).

## Commands

```sh
quest-host/angle/build.sh
make -C quest-host gles-fixtures check -j6
python3 quest-host/run-render.py --graphics gles --layout separate --output runs/quest-gles-separate-new
python3 quest-host/run-render.py --graphics gles --layout array --output runs/quest-gles-array-new
```

`--angle` selects a different ANGLE directory; the default is
`~/Code/chromium/src/out/angle-quest-host`. `check_render.py` applies the same
80-frame, four-phase stereo pixel and image-reuse checks as the Vulkan
fixture. For GLES it also requires:

- the Metal-binding and shared-event ordering lines;
- the layer-copy path for array runs;
- no other adapter message.

## Results

| Run | Layout | Frames | Compositor samples | Pixel sequence | Images |
|---|---|---|---|---|---|
| `quest-gles-separate-2` | separate | 80 | 79 | 0,1,2,0 | 4+4 |
| `quest-gles-separate-3` | separate | 80 | 79 | 0,1,2,0 | 4+4 |
| `quest-gles-array-1` | array | 80 | 80 | 0,1,2,0 | 4 |
| `quest-gles-array-2` | array | 80 | 79 | 0,1,2,0 | 4 |
| `quest-gles-array-3` (repo replay scripts) | array | 80 | 78 | 0,1,2,0 | 4 |

The first run (`quest-gles-separate-1`) failed at `xrCreateSession`
(`XR_ERROR_LIMIT_REACHED`): the adapter's free-slot lookup could never match an
empty slot. That is fixed.

Regression checks after the change:

- Vulkan array fixture: `quest-vk-array-after-gles` passes.
- Open Brush 2.32.0 startup (`quest-openbrush-after-gles`) passes, with no
  adapter use (the app stays on Vulkan).
- `make check` and all 21 Python tests pass. They include new bridge
  assertions that GLES reaches the mock host as `XR_KHR_metal_enable`, plus
  checker negative cases.

## Limits and next steps

- Colour swapchains only, with 1 mip, 1 sample and at most 2 layers. Depth
  swapchains are refused.
- The array path costs one GPU blit per layer per release. ANGLE's Metal
  backend has no `GL_OVR_multiview`, so SourceVR would render each eye
  separately.
- No native control exists, because Monado has no GLES binding on macOS.
- The ordering has no negative control: with plain clears, an unordered handoff
  may still produce correct pixels.
- Not yet run on PS VR2.
- SourceVR now runs through this path; see [quest-sourcevr.md](quest-sourcevr.md).
