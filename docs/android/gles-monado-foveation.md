# Quest GLES foveation with Monado-owned rate maps

19 November 2026: experimental, opt-in. The combined Mesa build and the Android
GLES adapter can consume Monado's `XR_MNDX_foveation_metal` v3 maps. An offscreen
Android ARM64 GLES fixture passes with fixed foveation and with synthetic eye
tracking supplied by a test-only Monado simulator patch. Physical headset gaze
and general game compatibility remain to be validated.

The next [shared foveation foundation](../../foveation/README.md) adds optional
shared Metal bindings/coordinate tables and protects explicit FDM precedence.
Its status and DXMT/stay-warped migration boundary are documented there.

## Mesa integration

The separate source checkout is `build/mesa-quest-gles`, on
`integration/quest-gles-foveation`. Existing external checkouts and the default
component selection are untouched. Recreate the combination with
[`android/zink/integrate.sh`](../../android/zink/integrate.sh), which refuses to
overwrite an existing directory:

- Base: `integration/native-alyx-20261115`, `0def217279c`.
- Zink/Metal export, WGL export, version diagnostics, surfaceless EGL, and
  EGL import/export/shared-event series: `b598022b`, `6512fad4`, `7dd363ca`,
  `daaf36e8`, `415b90ac`.
- Persistent shader cache: `92a75c67`.
- New, uncommitted driver work is preserved in
  [`monado-metal-rate-maps.patch`](../../android/zink/patches/monado-metal-rate-maps.patch).

These series cherry-pick cleanly onto the newer integration base. The older
`experiments/wine-implicit-foveation` branch is deliberately separate: it builds
its own maps and applies them to inferred intermediate targets. This experiment
uses Monado's exact map and per-image compositor association instead.

From this repository, with Homebrew Meson, Ninja, bison and LLVM available:

```sh
android/zink/integrate.sh
export PATH="/opt/homebrew/opt/bison/bin:$HOME/Code/alyx-native/workspace/alyx-mesa-py314/bin:/opt/homebrew/opt/llvm@23/bin:$PATH"
meson setup build/mesa-quest-gles-kk build/mesa-quest-gles \
  -Dplatforms=macos -Dgallium-drivers= -Dvulkan-drivers=kosmickrisp -Dbuildtype=release
ninja -C build/mesa-quest-gles-kk -j8
QXR_MESA_SRC="$PWD/build/mesa-quest-gles" \
  QXR_ZINK_OUT="$PWD/build/mesa-quest-gles-zink" android/zink/build.sh
make -C android OUT="$PWD/build/quest-foveation" gles-fixtures check
make -C android OUT="$PWD/build/quest-foveation" \
  MESA_SRC="$PWD/build/mesa-quest-gles" ZINK_OUT="$PWD/build/mesa-quest-gles-zink" \
  zink-foveation-probe
KK_METAL_FOVEATION=1 KK_FDM_DEBUG=1 \
  QXR_ZINK_PROBE="$PWD/build/quest-foveation/zink-foveation-probe" \
  QXR_ZINK_OUT="$PWD/build/mesa-quest-gles-zink" \
  QXR_KK_ICD="$PWD/build/mesa-quest-gles-kk/src/kosmickrisp/vulkan/kosmickrisp_mesa_devenv_icd.aarch64.json" \
  android/zink/probe.sh
```

`integrate.sh` uses local source repositories, with `THRESHOLD_WORKSPACE`,
`QXR_KK_SOURCE`, `QXR_ZINK_SOURCE` and `QXR_MESA_INTEGRATION` overrides. The new
checkout shares Git objects with the base repository, so retain that repository.
For commits containing the new Mesa code, follow its `AGENTS.md` and include
`Generated-by: LLM`.

## Map transport

`QXR_GLES_FOVEATION=1` enables the five host foveation extensions internally.
They are not advertised to the guest. Missing extensions or a transport older
than v3 fail explicitly. `KK_METAL_FOVEATION=1` is also required before the
Vulkan device/pipelines are created.

After the first projection submission identifies each eye's full swapchain
rectangle, `xrWaitSwapchainImage` updates an eye-tracked FB profile in Monado,
queries its packed Metal map with `verticalFlip=true`, and attaches that exact
map to the imported runtime texture. No application-side gaze-to-map recipe is
used. The first rendered frame remains unfoveated because eye layout is not
yet known. Monado binds each selection to its released image as usual.

The private process-local `kk_metal_foveation_set_texture` entry point retains
the map on the underlying Metal texture. Texture views find the same selection
through their parent. The render-pass descriptor retains the encoded map;
command-buffer references retain the corresponding shader parameter buffer.
Fragment shaders translate physical fragment coordinates back to logical ones.
Destroying an adapter swapchain removes its texture/map association.

`QXR_GLES_FOVEATION_FIXED=1` requests fixed-centre maps for controls.
`QXR_GLES_FOVEATION_TRACE=1` logs maps and standardized META centres/validity.

## Synthetic gaze

The Steam test modes found in this workspace were `XRIZER_FAKE_GAZE` and
`MWXR_GAZE_FOVEATION_TEST`. Those synthesize gaze in their respective bridges;
the inspected Monado simulated HMD did not expose an eye-gaze input.

For this test, [`monado-simulated-eye-gaze.patch`](../../android/zink/patches/monado-simulated-eye-gaze.patch)
adds an opt-in synthetic gaze input and eye role to Monado's simulated HMD.
`XRT_SIMULATED_EYE_GAZE=1` sweeps yaw and pitch relative to the head. It defaults
off and is only in the isolated source/build, not the installed runtime.

```sh
git clone --shared "$HOME/Code/monado-2" build/monado-quest-gaze
git -C build/monado-quest-gaze apply "$PWD/android/zink/patches/monado-simulated-eye-gaze.patch"
# Optional additive v4 borrow-only lookup, preserving the v3 GLES selecting query:
git -C build/monado-quest-gaze apply "$PWD/android/zink/patches/monado-metal-map-lookup.patch"
cmake -S build/monado-quest-gaze -B build/monado-quest-gaze-build -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DXRT_FEATURE_CLIENT_DEBUG_GUI=OFF \
  -DXRT_HAVE_BIGCERES=OFF -DXRT_BUILD_DRIVER_RIFT=OFF -DXRT_BUILD_DRIVER_RIFT_SENSOR=OFF \
  -DXRT_FEATURE_MACOS_PERFETTO=OFF \
  -DXRT_FEATURE_OPENXR_FB_SWAPCHAIN_UPDATE_STATE=ON \
  -DXRT_FEATURE_OPENXR_FB_FOVEATION=ON -DXRT_FEATURE_OPENXR_FB_FOVEATION_CONFIGURATION=ON \
  -DXRT_FEATURE_OPENXR_META_FOVEATION_EYE_TRACKED=ON \
  -DXRT_FEATURE_OPENXR_MNDX_FOVEATION_METAL=ON -DXRT_FEATURE_OPENXR_LAYER_FB_IMAGE_LAYOUT=ON
cmake --build build/monado-quest-gaze-build \
  --target monado-service openxr_monado tests_macos_service_gpu_sync -j8
KL_GLFB_BACKEND=zink KL_ZINK_DIR="$PWD/build/mesa-quest-gles-zink" \
  QXR_RENDER_LARGE=1 QXR_GLES_FOVEATION=1 QXR_GLES_FOVEATION_TRACE=1 \
  KK_METAL_FOVEATION=1 KK_FDM_DEBUG=1 MESA_KK_EXPERIMENTAL=custom_border \
  python3 android/run-render.py --output "$PWD/runs/quest-gles-new-gaze-test" \
  --graphics gles --layout separate --simulated-gaze \
  --build "$PWD/build/monado-quest-gaze-build" --binaries "$PWD/build/quest-foveation" \
  --icd "$PWD/build/mesa-quest-gles-kk/src/kosmickrisp/vulkan/kosmickrisp_mesa_devenv_icd.aarch64.json"
```

The simulator source tested was Monado `0a78d70db`. Build dependencies are those
of the existing macOS Monado fork. `--simulated-gaze` passes the opt-in through
the isolated service harness, which normally removes inherited test settings.

## Evidence and limits

- Combined Mesa: GLES 3.2, MSAA FBO, compute, texture import/export and shared-event
  ordering pass on Apple M5.
- Native GLES pixel test: two asymmetric maps rasterize 256×256 to 176×188 and
  168×192. Nine logical-coordinate gradient samples pass for each map and again
  after disabling it. This detects missing fragment-coordinate lowering.
- Fixed Monado fixture: `runs/quest-gles-monado-foveation-512/validation.json`;
  80 guest frames, 80 composed stereo samples, three reused images per eye,
  512×512 logical images rasterized to 288×288.
- VRFS Quest APK: `runs/vrfs-monado-synthetic-gaze/startup-validation.json`;
  300 successful Unity callbacks, 326 nonblack composed stereo samples,
  588 map/gaze selections across 31 revisions. Its 224×252 eye targets use
  physical extents from 144×155 to 160×184. Session focus, runtime-owned moving
  gaze, map application and image output pass. Visual correctness and game
  performance are not established by this startup test.
- Moving Monado gaze fixture:
  `runs/quest-gles-monado-synthetic-gaze-02/validation.json`; 80 guest frames,
  79 composed stereo samples, 158 valid gaze/map selections, revisions 2–9.
  Horizontal NDC centres sweep from -0.39833 to 0.33419. Physical eye extents
  vary between 284–288 pixels per axis. The acceptance gate requires valid
  moving gaze, changing maps, physical reduction and actual driver application.

The prototype supports separate, full-image 2D eye swapchains and single-sample
render passes with one colour attachment. Arrays, packed eyes, projection-image reuse in quad layers, changing view
assignments, native texture copies involving mapped images, and unsupported
MSAA/MRT mapped passes are rejected. It does not infer or foveate arbitrary
engine intermediate targets, fix their sampling, or establish a game-level
performance improvement. Fresh parameter storage is allocated per mapped pass;
reuse should be measured and optimized before enabling this generally.

Raw source probes see the GL image before the compositor's vertical flip; the
checker accounts for that layout. The offscreen fixture checks stereo interior
pixels, image reuse and timing; it is not a full visual quality assessment.
Do not select this driver/host or enable these flags in default app profiles
until the app's render path has been validated.

## Standalone helper extraction (19 November 2026)

The shared library is now maintained in
[`NikNakk/threshold-foveation`](https://github.com/NikNakk/threshold-foveation),
pinned by [`foveation/dependency.json`](../../foveation/dependency.json).
Both isolated drivers consume the universal `build/foveation-v0.1.0` install.
The GLES adapter continues using the selecting Get query. The additive Monado
v4 Lookup query is for future intermediate-renderer use, with independent map
lifetime and no released-image selection side effect. Its current extent is
the swapchain extent for the original lookup. The new extent lookup and opt-in
DXMT provider are described in [the provider notes](../../foveation/dxmt/monado-provider.md).

The existing GLES simulated-gaze fixture passes against this v4 candidate and
pinned KK library: 80 guest frames and 78 composed stereo samples
(`runs/quest-gles-pinned-v4/validation.json`). Separate tests validate the new
lookup's cache semantics; the GLES fixture exercises the existing selecting API.
Pinned native/Rosetta library, GLES gradient, explicit-FDM conflict and D3D11
regressions are indexed by `runs/foveation-extraction/validation.json`.
