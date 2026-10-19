# Native xrizer host adapter

Build without VeRantyx's renderer/readback objects:

```sh
make -C NativeARM/host KL=/path/to/patched-Klepton \
  OUT=/tmp/alyx-native-xrizer-build VR_RUNTIME=xrizer -j6
```

`XRIZER_VRCLIENT` must name the native ARM64 xrizer `libxrizer.dylib` (or packaged
`vrclient.dylib`). The adapter serves `VRClientCoreFactory` through Klepton's
existing `/vrclient.so` host-module redirect. It does not reinterpret Vulkan
handles, translate C++ interfaces or create another compositor. The two parties
must still agree on OpenVR interface versions and struct ABI; this has not been
validated with an actual ARM64 Alyx build.

`VERANTYX_OPENVR_ROOT` selects an isolated OpenVR registry directory instead
of the existing default under `~/Verantyx_VR_Drive`. Use xrizer's dual-driver
launcher to set the common Vulkan loader and one ICD for the complete process.
The default Makefile path remains VeRantyx's own runtime.

The ARM64 host builds and the adapter forwards the factory from the actual
xrizer dylib. The game has NOT been run. The existing host and Klepton
prerequisites still translate guest binaries and apply runtime instruction
repairs (including LuaJIT and video fixes). A no-game-binary-modification policy
therefore blocks using this host as-is: audit/replace these mechanisms first.
Steam authentication must still go through the owner's signed-in macOS Steam.
No launcher, global registry, Steam account or game content was changed here.
