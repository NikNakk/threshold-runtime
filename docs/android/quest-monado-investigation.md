# Quest ARM64 guests on Klepton and Monado

Initial investigation: 1 November 2026. **Feasible architecture; full
Quest-to-Monado operation and headset validation remain outstanding.** Start with Vulkan OpenXR,
then connect Klepton's existing OVRPlugin replacement, and treat direct VrApi
and GLES interop as separate work packages.

Implementation follow-up: [quest-host](../quest-host/README.md) now contains an
isolated bootstrap/dispatch adapter. Native boundary tests, Android-targeted
ARM64 ELF fixtures and real offscreen Vulkan session/stereo-pixel/reuse tests
pass. The public Open Brush APK reaches `FirstRunIntro` with evolving images
in Monado's output; see [MVP results and limits](quest-openxr-mvp.md).
Open Brush's Android OpenXR/Vulkan build is the app MVP, with the user's working
native macOS Unity/Metal build as a comparison. The source-only findings below
describe the original investigation; this follow-up is the later implementation
status.

## Proposed architecture

```text
Android ARM64 game code, executing on Apple Silicon
  Klepton ELF loader/relinker, Bionic/NDK/JNI/engine compatibility
    OpenXR guest calls ───────────────┐
    OVRPlugin calls → compatibility ──┼→ native OpenXR loader → Monado
    direct VrApi → future adapter ───┘    actions / spaces / timing / layers

Vulkan guest → Klepton Vulkan dispatch → selected macOS Vulkan ICD
              ↕ Monado OpenXR swapchain images on that same client device
GLES guest → ANGLE Metal → future Metal image/synchronization bridge
```

Native means ARM64 instructions execute directly, with relocation, TLS/x18
repair and ABI shims where needed. Android services and graphics APIs still
need compatibility implementations. Monado owns HMD/controller access,
display timing, final composition, distortion and timewarp. The guest adapter
must not independently timewarp or schedule a second synthetic display clock.

The current Alyx path is Linux/glibc ARM64 → Klepton → OpenVR/xrizer → Monado.
Quest is Android/Bionic ARM64 → Klepton → OpenXR → Monado. Reuse the loader,
graphics dispatch, diagnostics and isolated runtime-launch practices, but use
an Android frontend rather than adding Quest startup to `alyx_host`.
Quest OpenXR does not need xrizer's OpenVR translation.

## What is already present locally

Inspected source identities (working changes are part of the inspected state):

| Component | Revision / qualification |
| --- | --- |
| `workspace/klepton-application-gaze` | `6b27ae0afd0faba5ca31271b990b3096856082ee`; existing dirty `runtime/libc/kl_shim.c` |
| `workspace/alyx-verantyx` | `ce8aa386401235c0666c5745a7713f31e253966c`; existing host experiments |
| `workspace/monado-claude-upstream-clean` | `f9546dc08b963875d8e5ef178245e697d0cf4e36`; source capability is not proof of a particular installed binary |

| Surface | Evidence and implication |
| --- | --- |
| Android execution | Klepton `runtime/guest/kl_driver.c`, engine frontends, `runtime/kl_jni.c`, `runtime/jni/`, `runtime/guest/kl_nativeactivity.c`, `mains/m_boot.c`: Android startup infrastructure already exists. No ART/JVM; Java-heavy applications remain a separate barrier. |
| OpenXR interception | `runtime/xr/kl_openxr.h` and `.c`: replaces `libopenxr_loader.so`, including dynamic lookup. It is a synthetic runtime with its own handles, events, actions, swapchains and frame state, not a bridge to the system loader. |
| Vulkan | `runtime/gfx/kl_vulkan.c::mvk_open`: existing `KL_VULKAN_LIBRARY` selects explicit dispatch; otherwise it tries MoltenVK. The OpenXR implementation creates its own images and exports Metal textures to Klepton presentation. |
| OVRPlugin | `runtime/xr/kl_ovrp.h`: explicitly replaces `libOVRPlugin.so` **above** VrApi. Head/hand pose, frustum, eye transform, controller input, frame pacer, predicted-time and haptics seams are exposed. |
| Direct VrApi | No `vrapi_*` implementation found in this runtime. The build excludes `libvrapi` because the intercepted OVRPlugin chain never reaches it. Exclusion is not compatibility for games that call it directly. |
| GLES storage/sync | `runtime/gfx/kl_glfb.h`: Metal eye/layer texture providers and a GPU shared-event seam already exist. These are useful building blocks, not a ready Monado swapchain bridge. |
| ABI repairs | `runtime/xr/kl_ovrp_sret.S`: preserves Android indirect structure returns through x8. Retain this boundary when supplying Monado data. |
| Monado graphics | `src/xrt/state_trackers/oxr/oxr_session_gfx_vk.c`, `oxr_session_gfx_metal.c` and macOS port notes: native Vulkan and Metal client paths exist. Android GLES binding is platform-gated; passing an ANGLE EGL context to macOS Monado is not sufficient. |

Klepton's README reports Open Brush and multiple Oculus-path titles working
with its existing frontends. That establishes useful candidate coverage,
**not** compatibility with our Monado backend. No Quest APK was supplied or
selected for this investigation, and none was launched.

## OpenXR first: Vulkan bridge

Implement a separate opt-in guest-loader adapter behind Klepton's synthetic
library resolution. Load the host `libopenxr_loader.dylib` explicitly and resolve
its `xrGetInstanceProcAddr` through that library handle. Host lookups must never
re-enter guest `dlopen`/symbol resolution. Keep existing synthetic XR behavior
available for its existing frontends.

Use official Khronos headers and the registry for dispatch/layout definitions.
Do not grow another manually transcribed OpenXR ABI. Fixed-argument core calls
are promising forwarding candidates on ARM64 LP64, but verify sizes, enum
values, alignment, callbacks and calling conventions with a compiled Android
fixture. ARM64 alone does not establish every guest/host ABI contract.

The adapter needs these explicit boundaries:

1. **Android loader bootstrap.** Service `xrInitializeLoaderKHR` locally for
   the synthetic VM/context. Consume and validate Android instance-create
   metadata, then construct the host instance-create chain without Android
   pointers or extension names. Preserve supported non-Android chain elements
   through explicit handling; reject unsupported required functionality.
   Khronos defines these as JavaVM/Activity/Context values, which cannot be
   handed to a macOS runtime as real Android objects.
2. **Capabilities.** Guest enumeration is host-supported functionality plus
   deliberately implemented adapter functionality. Maintain a per-instance
   enabled-extension set and gate proc-address results accordingly. Android
   bootstrap compatibility can be local; Quest-specific hand tracking,
   foveation, passthrough, anchors, scene services and performance controls
   each need an explicit policy. Monado source containing an extension is not
   enough: inspect the selected runtime's actual enumeration and device support.
3. **One XR object model.** Forward core handles, actions, paths, events,
   spaces, view queries and frame calls to the host wherever possible. If an
   object needs wrapping, translate every associated input/output, including
   handles nested in layers and extension structures. Never mix Klepton's
   current singleton handles with native runtime handles.
4. **One Vulkan client device.** Use the same loader/ICD dispatch for guest
   Vulkan and the host XR binding. Audit enable1 extension-string/device
   queries and enable2 instance/device creation, including the supplied
   `vkGetInstanceProcAddr`. Respect Monado's physical-device and queue
   requirements. Guest `VkDevice`/`VkImage` values from one ICD cannot simply
   be interpreted by another ICD. Existing Alyx cross-process Metal sharing
   does not waive that within-client requirement.
5. **Runtime-owned images.** Enumerate and render into Monado OpenXR swapchain
   images. Preserve acquire/wait/release, array indices, image rectangles,
   formats, layouts, MSAA rules and GPU completion. Avoid Klepton's existing
   synthetic allocation/export path for these swapchains. Forward projection
   and quad layers with their original spaces and poses; do not flatten them
   into a single eye pair.
6. **Timing and lifecycle.** Use Monado's predicted display time, period,
   `shouldRender`, visibility/focus events and loss/exit behavior. Do not retain
   `klxr_WaitFrame`'s locally calculated `now + period` clock. Handle multiple
   waits/begins and discarded frames according to OpenXR. A native process
   host must also keep required macOS main-thread/event-loop work alive.
7. **Input.** First forward OpenXR actions and suggested bindings directly.
   Measure whether Monado maps Quest Touch-only bindings correctly to Sense.
   If needed, add a small binding translation with explicit grip/aim poses,
   trigger/squeeze, thumbsticks, buttons and haptics. Touch/proximity sensors
   without equivalents must not become invented physical measurements.

The adapter is a compatibility library, not a conformant Android runtime claim.
Intercept direct imports, `dlopen`, `dlsym` and proc-address routes consistently;
the Android loader/runtime broker should never be loaded accidentally.

## GLES is a second graphics milestone

### Reuse the Chromium ANGLE/Monado work

Follow-up inspection found an existing implementation reference that materially
reduces this work: `~/Code/chromium/src/device/vr/openxr/mac/README.md` and
`openxr_graphics_binding_metal.mm`, plus Monado's
`doc/macos-gpu-sync-chromium.md` and `doc/macos-chromium-runtime-sandbox.md`.
The Chromium checkout inspected on 1 November has HEAD `65f2d298137`.
This supersedes any implication below that the transport must be designed
from scratch.

- **Direct storage:** Chromium imports the IOSurface belonging to an eligible
  Monado Metal swapchain texture into an ANGLE-backed SharedImage. Rendering
  writes the runtime's storage directly. The documented eligible route is
  simple single-plane 2D color; arrays/depth retain other transport paths.
- **Fallback:** Chromium renders into its own IOSurface, then copies/renders
  into the runtime Metal texture. Its array projection route packs eye regions
  into a 2D transport image and transfers into runtime array slices. Reuse the
  format/origin/viewport and transfer logic as a reference, adapting to the
  Quest guest's actual texture layout.
- **Completion:** ANGLE end-write exports Metal shared-event obligations.
  Preserve unresolved fences and the highest value per event across retries;
  timeout/cancellation does not establish completion. Completed unchanged
  images need no new signal; resumed writes establish new obligations. Retire
  pending callbacks when a session/context is replaced. The copy itself must
  also complete before the host XR image is released.
- **Evidence:** The M3 record reports passing real ANGLE/Dawn producer tests
  and offscreen stereo pixel/reuse tests, including distinct eye colors and
  repeated image acquisition. The sandbox follow-up records passing sandboxed
  ANGLE pixels and recovery. These establish a useful transport contract;
  they do not validate Quest multiview GLES or this new guest adapter.

Klepton already has Metal texture providers and an
`EGL_ANGLE_metal_shared_event` fence path in `kl_glfb`. Connect those to a small
host Metal/OpenXR transport using the Chromium contract. Chromium's mailboxes,
SharedImageFactory, SyncTokens, Mojo and WebXR scheduling are browser-specific;
they should not become dependencies of `quest_host`. Verify which required
ANGLE extensions/patches exist in Klepton's vendored revision before porting
helpers. Reuse Monado's implemented IPC/storage layer as-is where applicable;
extract/adapt client helpers only after checking their per-file licenses.

The best first GLES experiment is therefore existing Klepton ANGLE → known
Monado Metal transport → stereo pixel/reuse fixture, with the copy fallback
available. Compare direct storage once synchronization is proven. Texture-array
and multiview imports remain separate gates; Chromium's successful Dawn-array
copy path is not evidence of direct GLES-array import.

Quest GLES textures are GL names in an ANGLE context. They are not native
Vulkan images and cannot be passed to `XrGraphicsBindingVulkanKHR`. macOS OpenGL
support would not by itself implement Android GLES/EGL interoperability.

Two designs deserve a bounded pixel/synchronization experiment:

- Give the host XR session a Metal binding, import its runtime textures into
  ANGLE using Klepton's existing Metal-provider mechanisms, and return GLES
  names to the guest. This could avoid copies but requires array/format support,
  correct ownership and completion on the command queue Monado observes.
- Keep ANGLE-owned images and perform a GPU copy into host Metal or Vulkan XR
  swapchain images. This is a reasonable correctness baseline; establish queue
  synchronization, array slices, origin and color-space behavior before trying
  to remove the copy.

Translate GLES/Vulkan/Metal format enums explicitly. Prove asymmetric eye
patterns, alpha/sRGB, cropped rectangles, array textures, resize and delayed
GPU completion. Reuse the existing Metal fence machinery where its contract
matches; texture availability alone does not establish completed rendering.
ANGLE Vulkan would be another backend investigation, not a prerequisite for
the first Vulkan OpenXR guest.

## Oculus APIs after OpenXR

There are three separate compatibility targets:

| API | Recommended approach | Additional work |
| --- | --- | --- |
| OVRPlugin `ovrp_*` | Keep Klepton's existing replacement and connect a Monado backend through native OpenXR. | Replace pose/time/input sources; drive wait/begin/end; allocate or copy eye/layer textures; map tracking origin/recenter, FOV, eye transforms, haptics, focus and device loss. Versioned structs/exports and sret thunks remain significant. |
| Mobile VrApi `vrapi_*` | Add a distinct `libvrapi.so` compatibility provider using the same native OpenXR backend. | Initialization/enter/leave, prediction/time conversion, tracking and velocities, device enumeration, controller state, haptics, swapchains and SubmitFrame2 projection/quad layers. Vulkan setup and GLES texture ownership are different paths. |
| Rift PC LibOVR/CAPI `ovr_*` | Outside the first Quest milestone. | Different application/runtime ABI and ecosystem; it is not the mobile API simply because both are Oculus-branded. |

For OVRPlugin, the existing setters/pacer are a useful seam but insufficient on
their own: current textures and layer records still feed Klepton's compositor.
Initially copy completed guest stages into acquired host images; later use
runtime-backed images where ownership permits. Drive submission from the guest
frame boundary, respecting separate main/render threads. Preserve per-layer
spaces, FOV, viewports, alpha, and array slices. Use Monado's located views,
grip/aim action spaces and frame time rather than synthetic head-relative hands.
Convert OpenXR time to the Oculus monotonic-seconds clock through a verified
clock mapping; do not assume an identical epoch or apply prediction twice.

Direct VrApi additionally needs Android/AAPCS64 struct-return/layout fixtures,
frame-index-to-predicted-time bookkeeping and a defined mapping for legacy
texture stages to acquired host images. Prioritize the measured exports of one
small native sample before attempting a general implementation. Requested
extensions such as depth/spacewarp or protected content need separate support.

Meta Platform services (`ovrplatformloader`, identity, entitlement, purchases,
social/cloud/network services) are independent of VR tracking/composition.
Monado cannot supply those services. Record each title's dependencies and the
existing Klepton behavior before declaring it runnable; offline graphics success
does not establish service compatibility.

## Adjacent projects

- [Klepton upstream](https://github.com/shinyquagsire23/Klepton) remains the
  relevant native-execution foundation. Compare upstream changes separately
  from our pinned local source; do not replace the working Alyx tree wholesale.
- [xrtransport](https://github.com/xrtransport/xrtransport) uses a client/server
  OpenXR transport for Android/emulator applications, with Vulkan graphics
  handling. It is a useful dispatch/extension reference, but adds a transport
  boundary that a native same-process adapter does not require.
- [Android-XR-Bridge/OVRPort](https://github.com/Android-XR-Bridge/OVRPort)
  documents an experimental source-built VrApi-to-OpenXR adapter, including
  projection conversion and Vulkan queue limitations. Evaluate it as a
  reference or separately tested component, not proven macOS support. Its
  Android build is not a drop-in Darwin library; inspect licensing and ABI
  dependencies before reuse. Upstream [ovrport/app](https://github.com/ovrport/app)
  is GPLv3; no code was copied for this investigation.
- [Meta's API distinction](https://developers.meta.com/vr/documentation/unreal/os-openxr-vrapi/)
  separates mobile VrApi from PC LibOVR and identifies OpenXR as the supported
  development API. That supports the proposed priority order.
- Khronos defines the Android pointers in
  [instance creation](https://github.com/KhronosGroup/OpenXR-Docs/blob/main/specification/sources/chapters/extensions/khr/khr_android_create_instance.adoc)
  and [loader initialization](https://github.com/KhronosGroup/OpenXR-Docs/blob/main/specification/sources/chapters/extensions/khr/khr_loader_init_android.adoc).

## Implementation sequence and acceptance

| Stage | Deliverable | Exit evidence |
| --- | --- | --- |
| 0 | Separate `quest_host`, Android startup, pinned component builds, import/API inventory and isolated Monado profile | A native Android ARM64 fixture initializes through Klepton without Steam, glibc host setup or an Android broker; records missing imports and required XR extensions. |
| 1 | Vulkan OpenXR loader adapter | ARM64 NDK-built hello_xr or equivalent fixture executes through Klepton; host mock runtime proves Android chain filtering, proc-address dispatch, enabled-extension checks, callback ABI, frame/layer and swapchain forwarding. |
| 2 | Monado integration | Simulated-HMD render checks prove per-eye pixels, arrays, crops, image ownership, action forwarding and orderly session loss/relaunch. Compare native-host and translated-guest fixture behavior. |
| 3 | First real application | Open Brush's Vulkan OpenXR APK is a candidate because Klepton already has that route. Audit the exact APK/version first. Verify JNI/assets/audio, input/haptics and sustained frames; then user headset checks establish tracking/FOV/pacing. |
| 4 | OVRPlugin | Small legacy fixture, then one locally available title matching known Klepton support; Monado owns tracking, actions and composition throughout. |
| 5 | GLES and direct VrApi | Independent graphics-interop and VrApi ABI/submit fixtures, followed by exact-version title tests. Order these by the actual target title's API/renderer. |

Existing Klepton `xrspace` and `xrinput` fixtures cover its synthetic runtime;
they do not validate forwarding to Monado. Add tests at the new boundaries.
Record runtime/ICD identities, guest hashes, required extensions, predicted vs
submitted times, completed vs repeated frames and actual input profile. Keep
new builds and userdata separate from Alyx. Hardware checks remain user-run
under the Monado checkout's instructions.

This investigation was source inspection plus primary-source research. No
runtime changes, builds, game execution or hardware tests were performed.
The next concrete task is stages 0–1: an isolated Android Vulkan OpenXR fixture
and loader adapter, before spending time on a large commercial game's startup.
