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

## Constrained host scaffold (20 October 2026)

This opt-in build excludes `kl_luafix.c` and `kl_guestfix.c`. The replacement
interposes `lua_VALVE_OVERRIDE_MMAP` and passes five null callbacks to the
image's original setter, selecting Valve Lua's built-in mmap fallback. It
performs no executable-page writes. Native fixtures test setter binding,
repeat calls and refusal on a missing image/symbol or recursive binding.
**They do not execute Valve Lua or validate its allocation lifecycle.**

```sh
make -C NativeARM/host KL=/private/tmp/alyx-klepton \
  OUT=/private/tmp/alyx-constrained-host-build VR_RUNTIME=xrizer \
  HOST_MODE=constrained -j6
make -C NativeARM/host KL=/private/tmp/alyx-klepton \
  OUT=/private/tmp/alyx-constrained-host-build VR_RUNTIME=xrizer \
  HOST_MODE=constrained check-lua-builtin check-thread-probe
/private/tmp/alyx-constrained-host-build/alyx_host --constrained-check
python3 NativeARM/host/tests/check_constrained.py \
  /private/tmp/alyx-constrained-host-build/alyx_host
```

Use a separate output directory per mode. A `.host-mode` marker rejects mode
changes once written. `legacy` remains the default. Do not reuse an old output
directory with no marker when first switching modes; create a new one.

**This is a preflight scaffold, not a runnable constrained game host.** It
returns status 2 for both `--probe` and `--game` before guest loading or runtime
setup. No environment variable bypasses the gate. The linked Klepton runtime
still contains its generic patch table, raw-SVC rewrites and Vulkan semantic
substitutions; these are unreachable through the scaffold. A future runnable
mode must explicitly disable/replace them, rather than just removing this gate.
The legacy build retains its existing behaviour and must not be used as a
substitute for this audit.

The native thread probe fixture exposed an additional limitation: a joined
pthread's kernel thread may be retained by macOS, and `proc_pidinfo` still
reports it alive. Factoring this query into `kl_thread_probe` allows testing
current/live/terminated Mach thread IDs, but **does not implement Linux guest
thread-exit semantics**. Correct lifecycle tracking must include guest thread
creation, return and explicit exit; cross-process `tgkill` and signal errno
handling also need review. The video patch cannot be declared unnecessary on
the strength of the existing kernel query.

Still unverified: Valve Lua mmap/mremap growth, shrink, allocation failure,
47-bit addressing and teardown; page-size handling outside Lua; guest syscall
translation and actual Alyx/OpenVR/Vulkan calls. No game was launched here.

### Managed guest-thread prototype

With the matching experimental Klepton revision, `KL_GUEST_THREAD_TRACKING=1`
uses managed guest lifetime for signal-zero thread probes, rather than the
kernel query. Default remains off. Entries stay live through guest cleanup,
pthread-key and C++ TLS destructors, then disappear even if macOS retains a
kernel thread. Interposed Linux syscall 93 exits the current pthread in this
mode; cross-process tgkill queries return ENOSYS. Raw SVC and nonzero signals
remain separate work.

```sh
make -C NativeARM/host KL=/private/tmp/alyx-klepton \
  OUT=/private/tmp/alyx-constrained-host-build HOST_MODE=constrained \
  VR_RUNTIME=xrizer check-guest-threads
```

This runs real Klepton/host shims with owned native callbacks and a 30-second
timeout, without loading ELF/game code. Nine lifecycle cases cover return,
exit, deferred cancellation, C++ TLS, repeated pthread-key destructors, detached
threads, interposed syscall(exit) and nested/cross-domain destructor registration,
plus live/dead signal-zero queries and
100 fast return/exit cycles. The constrained launch gate stays in place.
Actual game glibc unwind/cancellation ABI, unmanaged guest callbacks, async
cancellation, fork, raw SVC/clone/clear_child_tid and nonzero-signal semantics
are unverified. See Klepton's `GUEST_THREADS.md` for the scope of this prototype.

### Raw SVC execution guard fixture

With the matching Klepton `KL_SVC_POLICY=reject` implementation:

```sh
make -C NativeARM/host KL=/private/tmp/alyx-klepton \
  OUT=/private/tmp/alyx-constrained-host-build HOST_MODE=constrained \
  VR_RUNTIME=xrizer check-svc-guard
```

Owned ELF fixtures verify conservative refusal of SVC candidates before guest
mapping, malformed executable ranges/headers, truncated files, invalid policy
and pretranslated-image bypass. No guest instructions execute. This guard is
not syscall emulation and does not resolve TLS/x18 ABI translation permissions.
The constrained host's unconditional execution gate remains in place.
Klepton's separate `KL_VK_STRICT=1` mode now preserves graphics requests and
returns driver errors rather than using its legacy feature repair/stub paths;
see `VULKAN_BACKENDS.md` in that checkout for native driver tests.
