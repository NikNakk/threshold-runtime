# Native xrizer host adapter

Current checkpoint: private-memory ABI translation is user-authorized. The
constrained host now runs only with explicit `--run-constrained`. Actual Valve
Lua allocator tests and a headless Source2Main/xrizer startup pass as described
at the end. Earlier preflight-only restrictions below record prior milestones.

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


## Authorized ABI translation and first headless startup

The user authorized necessary private-memory ABI translation on 20 October.
Installed game binaries remain unchanged; kl_luafix/kl_guestfix are excluded.
`HOST_MODE=constrained` remains default-blocked until `--run-constrained` is
explicitly passed. It then forces strict Vulkan, managed thread tracking,
trap-code SVC handling and generic patch-table off. It forces real constructors
on and clears constructor-skip/pretranslated-image overrides. A pre-constructor
hook rejects unresolved imports, ABI refusals and untrapped SVC candidates.
It installs the Lua setter replacement for both probes and engine execution.

`valve-lua-test` now exercises the actual owner's libvscript with GNU C++/unwind
runtime dependencies from verified Debian package-index hashes. Three rounds
check strings up to 8 MiB, 262144-element table growth and contents, full GC,
zero live Lua mappings after close, and allocation failure/recovery. Three
mremap attempts return ENOSYS and successfully fall back. The real ELF setter
GOT binding is checked; the original low-address Lua branch remains unchanged.
No Lua/video text patch is installed. Actual engine Lua setup/VR play remains
unverified. The C `floor` function is now correctly forwarded, rather than
left unresolved.

`valve-preflight` enables KL_LOAD_NO_INIT for mapping/relocation only. Engine,
Vulkan renderer, VR, video and client modules pass with zero unresolved imports
and translation refusals. libvideo has 1703 SVC sites, all converted to reserved
fatal BRK markers; they are NOT assumed harmless or replaced with NOPs. Any
executed marker stops with an unsupported-operation diagnostic. These are not
working Linux raw syscall semantics. All five constructor probes subsequently
pass, including the client, without reaching a marker or glibc zero stub.

The new scripts are explicit, isolated tools:

- fetch_lua_runtime.py fetches selected Debian ARM64 runtime packages over HTTPS,
  verifies package sizes/SHA256 against the recorded index, extracts libraries
  and copyright files, and installs nothing. Default packages are libstdc++6
  and libgcc-s1; libuuid1 is also supported for engine tests.
- clone_game_root.py creates a NEW APFS clonefile content root, overlays original
  ARM64 depot files, and refuses existing outputs/full-copy fallback/input
  symlinks. Cloned files have separate inodes; writing a clone is tested to
  preserve source bytes. It does not use the old rm-rf/symlink content script.
- prepare_guest_dir.py creates a NEW flat ELF library lookup directory. Exact
  filenames take priority over generated SONAME aliases, retaining distinct
  .so/.so.N inputs. Adreno ICD/mimalloc exclusions match the existing host path.
- run_valve_lua.py creates a NEW isolated test directory, derives setter/branch
  locations from the actual ELF, bounds execution and hashes all five libraries
  before/after. It never invokes Source2Main.
- launch_xrizer.py uses xrizer's dual-ICD wrapper/census, requires a cloned root,
  isolates OpenVR registry, guest HOME, cache/config and Steam-discovery files,
  and records command/environment/results. Native Darwin HOME stays unchanged.
  The Steam bridge uses the real running macOS client and ownership/authentication
  path; constrained launches refuse a missing client instead of fabricating a
  process ID. They do not write the real ~/.steam discovery files.

A bounded `--no-xr-runtime` startup reached Source2Main, loaded the real macOS
Steam client and native xrizer, then hit the deliberate OpenXR-unavailable
checkpoint. The process exited 0 on the engine's VR failure path; that is NOT
successful gameplay. The explicit invalid XR_RUNTIME_JSON prevents runtime
fallback, so Monado/headset access was excluded. Steam client loading and API
callbacks were observed; full gameplay/ownership progression was not proven by
this early-exit run.

For the first user headset test, from this checkout:

```sh
python3 NativeARM/scripts/launch_xrizer.py \
  --root /private/tmp/alyx-native-game-root \
  --libs /private/tmp/alyx-native-guest-libs-ready \
  --output /private/tmp/alyx-monado-first \
  --runtime-json /Users/nickkennedy/Code/monado-2/build/arm64/openxr_monado-dev.json \
  --timeout 120
```

Native macOS Steam must be running and signed in to the owning account. This
uses MoltenVK by default. Output must be new for each run. Logs are under
`backend/run.log`, with driver census and launch manifests beside it. The first
test should establish whether it reaches the menu and draws stereo correctly;
no headset/GPU-frame benchmark or actual foveation API trace is claimed yet.
KosmicKrisp selection is available with --driver kosmickrisp --icd PATH, but its
known missing VK_EXT_metal_objects still blocks Monado interoperability.
