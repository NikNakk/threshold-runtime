# Native Quest and Alyx foveation candidates

The local stacks use Monado `v25.1.0-2746-g4bdc82e50` and threshold-foveation
0.5.0 (API level 5, commit `58c1aa3099fc`). Quest uses the Mesa
`integration/kk-shared-foveation` pin for both Zink and KosmicKrisp. The Alyx
baseline uses the existing native KK binary from `0def217279c1`.

These stacks match the installed Monado service at test time. Select one for
a launch from the runtime checkout:

```sh
bin/threshold-run "$PWD/profiles/quest-30176fea-5938-4268-b393-c54300d6c138.json" \
  --stack "$PWD/build/native-foveation/candidate-stack.json" \
  --env QXR_GLES_FOVEATION=1 --env KK_METAL_FOVEATION=1

bin/threshold-run "$PWD/profiles/alyx.json" \
  --stack "$PWD/build/native-foveation/alyx-baseline-stack.json"
```

VRFS and SourceVR use the direct Zink path. Monado supplies a map for each eye
and the compositor reconstructs the corresponding image. Alyx's profile uses
xrizer in application gaze mode. The game supplies its own Vulkan density map
and offsets, including for its subsampled-depth path. The desktop implicit KK
profile experiment remains on its own branch. The package pins are
`quest-gles-foveation`, `alyx-client-fdm-baseline`, and the experimental
`alyx-client-fdm-opt-in-guard`. The active package selection was left in place.

## Validation

The records are under `runs/native-foveation/`. Quest rendered 80 fixture
frames in each of the moving, fixed and unfoveated arms, with 79, 79 and 78
exact compositor samples respectively. VRFS completed 300 Unity callbacks
with moving synthetic gaze, maps applied to both eyes and 318 nonblack stereo
samples. SourceVR completed a 20-second startup probe with driver-confirmed
maps on both eyes and 732 nonblack stereo samples. Open Brush and Open Blocks
selected Vulkan, which bypasses this GLES adapter. Open Blocks completed its
300 callbacks and failed the GLES foveation checks. Open Brush missed its first-run introduction
checkpoint within its 300-callback run.

The broad KK build and the narrow shared-map port reached Alyx's first
compositor submission and then logged worker-thread allocator faults during
Metal render-encoder creation in explicit-FDM command replay. Gating the
external-map lookup on image copies alone did not prevent the fault. The
existing KK binary and a fresh build of its unmodified source each completed
a matched 70-second control without a fault using the simulated HMD.

The last experimental snapshot adds the shared Metal map changes from
`83c465e00a85` to `0def217279c1` and gates external-map lookups during image
copies and pass setup on `KK_METAL_FOVEATION=1`. It completed the matched
70-second run, the explicit full-rate precedence probe and all 18 signed
offset suite cases. In a separate fake-gaze capture, KK recorded nonzero shifts
and 24,576 mapped passes with zero full-rate fallbacks before the allocator
fault recurred in the explicit-FDM replay path. With the same fake-gaze
settings, the preceding driver logged 8,192 mapped passes before faulting in
the AGX render-context destructor. Both builds therefore still have a
stability blocker under controlled gaze. The experimental manifest is
`build/native-foveation/alyx-isolated-stack.json` and its source diff is
`build/native-foveation/alyx-client-fdm-isolated.patch`.

The Quest and Alyx runs used simulated headsets. Physical headset rendering,
eye tracking, and gameplay stability remain open.

## Angular profiles for native Quest launches

The opt-in angular stack offers the same centre, strength and falloff choices
as NotProton. Run either native graphics path with the same settings:

```sh
bin/threshold-run sourcevr --stack "$PWD/build/native-angular/candidate-stack.json" \
  --set foveation=angular --set centre=tracked --set strength=default \
  --set falloff=gaussian-clamped --set sigma=20.74

bin/threshold-run openblocks --stack "$PWD/build/native-angular/candidate-stack.json" \
  --set foveation=angular --set centre=tracked --set strength=fewest \
  --set falloff=smoothstep
```

| Setting | Values |
| --- | --- |
| `foveation` | `off`, `angular`, or `fb-high` for the GLES comparison |
| `centre` | `tracked` or `fixed` |
| `strength` | `default` (0.30, 12°, 27°), `fewer` (0.25, 10°, 22°), `fewest` (0.25, 7°, 18°) |
| `falloff` | `smoothstep`, `gaussian-clamped`, `gaussian-floor`, `gaussian-core` |
| `sigma` | Gaussian width in degrees. The provider defaults to 15°. |

Angular defaults to tracked gaze, default strength and smoothstep. The fixed
centre and sustained gaze-loss fallback use Monado's 20°/35° angular geometry.
In fixed mode the two lower strength presets share the same peripheral rate.
The example Gaussian width comes from the tracked PS VR2 study. Use the
app's target dimensions and FOV for a matched-budget comparison.

Monado builds both profiles through `threshold-foveation`. For direct GLES,
it binds the Metal rate map to the swapchain image and supplies that image's
decoded coordinates to the compositor, accounting for the GLES vertical flip.
For Vulkan, it publishes the two-eye process profile for KosmicKrisp to apply
to eligible scene targets, including two-layer stereo multiview. KK keeps the
imported Vulkan swapchain images ordinary and reconstructs on output. The
angular settings apply to Android profiles. Alyx uses its own FDM.

The candidate uses the installed service build `v25.1.0-2746-g4bdc82e50`.
Apply the [Monado client patch](monado/native-angular.patch) to `4bdc82e50`
and the [KK driver patch](kk-native-angular.patch) to desktop KosmicKrisp
`12b86ad35e0`. Build both against threshold-foveation 0.5.0 and snapshot the
client, KK and APK-backed Quest host with the matching service and Zink
packages. The Monado client advertises `XR_MNDX_foveation_metal` version 8.

The `native-angular-candidate` pin retains the tested package. Its offscreen
runs are under `runs/native-angular/`. The GLES fixtures each rendered 80
frames and passed exact stereo pixel checks for fixed and tracked clamped
Gaussian. SourceVR applied angular maps during synthetic gaze interruptions.
Open Blocks completed 240 callbacks, with driver-confirmed mapped Vulkan
stereo multiview passes. The Vulkan array swapchain fixture passed its exact
stereo check, and the explicit-FDM precedence test and all 18 offset cases
passed with implicit foveation enabled. Headset coverage remains open.
