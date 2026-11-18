# Gorilla Tag launch diagnosis

The imported Quest build tested on 2026-11-17 does not reach graphics startup on
the selected KosmicKrisp stack. Import preparation succeeded, but runtime
compatibility is unverified.

## Observed failure

The Threshold XR run `quest-437656a8-536a-4270-a6e2-545977c16b73-20261117T195939Z`
exited with SIGABRT (exit code 134) after about 2.5 seconds. Unity loaded its
engine, IL2CPP and OpenXR plugin, created an OpenXR instance, selected the PS VR2
devices and successfully created a Vulkan instance. Device creation then returned
`VK_ERROR_EXTENSION_NOT_PRESENT`. Unity raised “Unable to initialize the Unity
Engine Graphics API.” No EGL swaps occurred.

A bounded reproduction with `KL_VK_FOVEATION_TRACE=1` and
`VK_LOADER_DEBUG=error,warn`, using the same host, loader, ICD and app tree,
identified the rejected extension:

```text
loader_validate_device_extensions: Device extension VK_KHR_external_memory_fd not supported by selected physical device or enabled layers.
vkCreateDevice: Failed to validate extensions in list
```

The app's `libngfx_rs.so` registers a Unity Vulkan interceptor. Its
`hooked_vk_create_device_wrapper` runs immediately before the failing request,
and the library contains the `VK_KHR_external_memory_fd` extension name and
external-texture code that uses FD memory export. This points to the graphics
plugin's FD sharing requirements as the compatibility gap. No supported disable
switch was identified during inspection.

The initial missing Monado Unix socket message is not the original launch
blocker: that run subsequently created its OpenXR instance and selected physical
devices. A sandboxed reproduction failed earlier to access Monado/GPU resources;
the extension failure was reproduced with host resource access.

## Fix boundary

Do not advertise FD memory export or silently remove the requested extension to
report successful startup: the plugin contains code that actually needs it.
A working path needs an implemented sharing translation, a supported plugin
fallback, or a validated alternative graphics backend. This diagnosis does not
establish that later graphics, platform services or gameplay will work.

Diagnostic logs for this investigation were written to
`/tmp/gorilla-launch-diagnosis/game-unsandboxed.log`; the original launch folder
under the workspace's `runs/` retains `game.log` and `run.json`. The installed
host, imported APK/tree, profile and service configuration were not changed.

## Recording interop and launch control

The installed `liblck_rs.so` depends on both `libngfx_rs.so` and
`libmediandk.so`. Static inspection shows that it calls
`ngfx_create_external_texture` and `ngfx_get_external_texture_info`, then
passes the returned FD and size to an indirect call with
`GL_HANDLE_TYPE_OPAQUE_FD_EXT` (0x9586). The library resolves
`glImportMemoryFdEXT` and `glTexStorageMem2DEXT`, and its encoder setup calls
`AMediaCodec_createInputSurface`. It also calls the staging texture API.
Which conditions select staging and which synchronization operations the
recording path needs remain unverified at runtime.

KK can provide shareable Metal texture backing. The guest GLES adapter would
also need to resolve the FD to that backing and bind it into ANGLE. The
existing `EGL_METAL_TEXTURE_ANGLE` path in `gles_metal.m` already demonstrates
the latter operation. Klepton's media shim exposes decoder creation but does
not expose encoder creation or encoder input surfaces. A useful recording
fixture would check changing Vulkan pixels in a GLES texture after the
producer signals completion, then verify that the encoder receives them.

Two bounded controls used Klepton's existing `KL_VK_STRICT=0` mode with the
same driver and separate scratch userdata. The mode changes more than the
extension list, so it is a diagnostic control. In both runs the shim omitted
the unsupported FD extension, Vulkan device creation succeeded and Unity
entered the frame pump. Both still exited via SIGABRT before any confirmed XR
session. The logs show a Unity OpenXR Display subsystem load error followed
by `xrPollEvent: XR_ERROR_FUNCTION_UNSUPPORTED`. They also report a missing
`Build.SUPPORTED_ABIS` JNI value later in startup. Explicitly setting
`LANG=en_US.UTF-8` changed the locale presented by JNI, but the
`SelectedLocale is null` errors and abort persisted. The cause of the later
abort has not been isolated.

## ABI fix and missing expansion data

The macOS crash report for the English locale control locates the abort in
Klepton's `klj_field_value` while Unity reads `Build.SUPPORTED_ABIS`.
The [Klepton patch](../../android/klepton-android-supported-abis.patch)
returns the ARM64 guest ABI as a Java string array. An isolated patched host
passed `make -C android check` and got past this field in Gorilla Tag.
The same launch still failed to load the Unity OpenXR Display subsystem, and
later aborted on the unimplemented Backtrace ANR watchdog constructor.

The APK identifies itself as `com.AnotherAxiom.GorillaTag`, version code
`30985`, and contains `assets/unity_obb_guid`. It does not include the Unity
OpenXR subsystem manifest or Addressables runtime data. The latter agrees
with Unity's `RuntimeData is null` and missing locale errors during startup.
The expected main expansion file is
`main.30985.com.AnotherAxiom.GorillaTag.obb`. No matching file was found
locally. New imports of a Unity APK with this marker now require its matching
OBB. The importer checks the build GUID and copies the expansion, and the
launcher links it into the run's OBB directory. The effect of the missing
data on the Display failure must be verified with the matching OBB.

## Version 31308 with the matching OBB

The downloaded version 31308 pair passed the importer GUID check, and Unity
loaded LCK settings from its resources. With strict Vulkan, the recording
plugin still requests the unsupported `VK_KHR_external_memory_fd` extension.
With the non-strict diagnostic mode and the
[Klepton JNI assignability patch](../../android/klepton-jni-assignable.patch)
on top of the ABI patch, the game reached a focused PS VR2 OpenXR session and
submitted a projection layer. It later aborted when Klepton could not resolve
the Backtrace ANR watchdog constructor. This was an isolated host build.

On the same installed Monado service, Open Blocks reached a focused Vulkan
session and continued submitting projection layers for its bounded run.
Open Brush created its Vulkan device and XR session, then stalled at
`XR_SESSION_STATE_READY` until the host watchdog fired. These controls rule
out a persistent service-wide failure of Unity Vulkan sessions.

The shipped local version 31308 profile now uses the staged Quest host and
the matching managed OBB. The host handles the two Android Backtrace
constructors without Android crash reporting and answers Unity's
`StatFs` calls from the guest path's host filesystem. The profile opts in
to omitting just the unsupported memory FD extension. A bounded 32-second
run reached a focused session, submitted projection frames past frame 2000,
and exited normally. FD recording, Meta audio spatialization, and gameplay
were not validated.
