# APK-backed assets: VRFS investigation

Investigated 2026-11-18 against the local VRFS version-code 611 APK and Klepton
checkout `9fb92c5f2cb3a4692b3ebd2e411f22f6d4baf489` with local patches.
An experimental opt-in implementation is now available. Existing imports and
the standard Quest host remain unchanged; extracted assets have not been removed.

## Opt-in prototype

Build with `make -C android APK_ASSETS=1 OUT=/tmp/quest-apk-assets check`.
The build refuses the standard `quest-mvp` output directory in this mode.
Import a Unity app with `quest_import.py --apk-assets` and the usual import
arguments, explicitly supplying this host through `--components-json`. The new
profile sets `QXR_APK_ASSETS=1`; a standard host rejects that setting instead of
attempting to launch an incomplete extracted tree. Preserve any app-specific
Monado client and rendering configuration from the working profile when testing.

`--apk-libraries` additionally keeps native libraries in the APK and implies
`--apk-assets`. It sets `QXR_APK_LIBRARIES=1` alongside `QXR_APK_ASSETS=1`.
The loader adapter decompresses requested ELF files directly into read-only
anonymous input mappings, then uses Klepton's existing dependency parsing,
relocation, instruction repair and executable-image protection. These temporary
input mappings are released with `munmap`; libraries are not extracted to disk
by this loader path. Both stored and deflated entries are checked against their
declared size and CRC before the loader receives their bytes.

Dependency scanning and image loading currently decode a library separately.
This trades additional startup CPU/memory work for removal of permanent library
copies. Reusing that decoded input across the two phases is a future optimization.

SourceVR is supported through a checked `apk-aliases.tsv` sidecar: its native
graph names libraries stored as hashed APK blobs, and its overlay/VR manifests
name content-addressed asset blobs. Preparation verifies those content hashes
and writes aliases for the expected `lib/arm64-v8a/` and
`data/sourcevr_runtime_data/` paths. The native host mounts the same archive
adapter before booting the activity. Alias targets cannot occupy the writable
`SourceVRPort/user` namespace. An existing identical packaged library can satisfy
an alias; a conflicting entry is rejected.

`android/apk_assets.c` provides the archive index and read-only IO adapter.
An opt-in forced-include header connects Klepton's C host calls, including
Java/native asset readers and guest libc, without modifying its adopted source
checkout. Checked build-time overlays make Java asset streams lazy and let
native asset buffers map stored entries directly, with the mapping base and
lifetime tracked separately from the returned data pointer. Native asset file
descriptors expose the actual APK offset and length, and reject compressed
entries. The adapter also covers ordinary file windows, stdio, `fileno`,
descriptor duplication, stat/access and directory listings.

Compressed opens and ordinary guest `mmap` fallback materialize an unlinked
temporary file on demand. Its storage is released with its descriptors/mappings;
there is no persistent cache or automatic eviction of active app resources.
Repeated opens may repeat decompression. Stored `AAsset_getBuffer` access uses
an aligned APK mapping with a pointer into it, avoiding this fallback.

This is not a complete POSIX filesystem: directory-descriptor operations and
less common file APIs need further coverage, as do Objective-C media paths that
bypass the C adapters. ZIP64, encrypted and unsupported-compression asset entries
are rejected. The mode remains opt-in pending wider application and hardware
validation.

## Local validation results

VRFS version code 611 was prepared in separate temporary installations, retaining
the original immutable APK and the existing Monado/Zink configuration:

| Mode | Prepared app-tree bytes | Extracted native libraries |
| --- | ---: | ---: |
| Original installed tree | 1,356,762,657 | 26 |
| APK-backed assets | 203,860,213 | 26 |
| APK-backed assets and libraries | 712,957 | 0 |

The APK is retained in every mode. These figures are logical tree sizes, not a
measurement of APFS physical block sharing. The combined mode's remaining tree
contains decoded resources, manifest/version metadata, a preparation record,
an original manifest copy and the 404-byte boot configuration.

The asset-only trial reached a focused session and its captured release-1600
frame showed VRFS's **Choose Position** menu. The combined trial also reached
a focused session; a 45-second run captured the same menu at release 1600 with
no extracted `.so` files. Logs show libraries decoded into memory and only the
404-byte boot config materialized as an asset. Runs ended through the launcher's
timeout without a crash. Meta audio-plugin errors remain, as in the existing
setup; gameplay, controller interaction and the physical headset image were
not validated by these captures.

Native fixtures exercise stored/deflated/empty entries, decompression chunk
boundaries, CRC failure, malformed/traversing archives, EOF/seeking, parallel
reads, descriptor duplication, stdio, native asset buffers and offsets, mapped
fallback files, directory listing and write rejection. The memory-only library
fixture runs with temporary-file creation unavailable. AddressSanitizer and
UndefinedBehaviorSanitizer are enabled for these fixtures. Both the normal and
experimental host builds also run the bridge and ARM64 guest fixtures.

The trials above retained the original profiles and extracted trees. Subsequent
profile activation is recorded below; the old trees remain available.

### Local Android profile activation

On 2026-11-18 the five active Android profiles (Open Blocks, Open Brush, Gorilla
Tag, VRFS and SourceVR) were switched to separate APK-backed preparations and the
permanent `build/quest-apk-backed/quest_host`. Both APK modes are enabled. Their
Monado client selection matches the installed service; the previous profile
files and extracted trees were retained for rollback. All five staged profiles
passed non-launching preflight checks before activation.

SourceVR's existing `SourceVRPort/user` directory was archived independently and
every one of its 222 files, including 78 save-related files, was hash-verified
against that backup. The new `quest-env` retains the exact original
`SOURCEVR_WRITE_GAME_PATH` and `VALVE_GAME_PATH`. Its new user-directory symlink
also points to the original directory. No save data was moved or replaced.
The installed APK's 1,082 SourceVR aliases and all 31 graph libraries were checked
without executing guest code; the libraries decoded as ELF files. SourceVR was
left for the user to test rather than starting the engine against their saves.

The activated preparations contain roughly 61 KB (Open Blocks), 113 KB
(Open Brush), 736 KB (Gorilla Tag), 713 KB (VRFS) and 209 KB (SourceVR) of app-tree
files. These exclude the retained APK/OBB archives, shared retail content and
writable user data. The old trees have not been deleted, so their space has not
yet been reclaimed.

## Measured opportunity

VRFS contains 374 asset files:

| ZIP encoding | Files | Uncompressed bytes | Bytes in APK |
| --- | ---: | ---: | ---: |
| Stored | 337 | 1,096,043,488 | 1,096,043,488 |
| Deflate | 37 | 50,204,833 | 10,057,980 |

About 95.6% of the asset bytes are already contiguous, uncompressed ranges in
the APK. The largest is `assets/bin/Data/data.unity3d` (922,192,611 bytes).
Its local ZIP header resolves to data offset 230,385,888.

Direct `pread` checks at the start, middle and end of every stored asset matched
Python ZIP-reader output. This verifies the archive layout, not the guest's
runtime access patterns or a working APK-backed launch.

All 337 stored asset offsets are unaligned to this Mac's 16,384-byte pages.
The largest file's offset has remainder 10,464. A simple translation from a
loose file's offset to an APK offset therefore cannot satisfy ordinary `mmap`.
Whether Unity maps this file rather than reading it remains unmeasured.

VRFS's compressed `global-metadata.dat` is 41,839,892 bytes uncompressed. It
must be decompressed for consumers requiring a contiguous pointer or mapping.

The two installed Gorilla Tag versions have very different distributions:
version 30985 has 71,681,615 stored asset bytes and 825,614,698 deflated bytes;
version 31308 has 61,134,541 stored and 560,062,402 deflated bytes. VRFS's
potential savings should not be generalized to all Quest applications.

## Existing runtime seams

Paths below are relative to Klepton's `runtime/` directory:

- `jni/kl_jni_io.c`: Java `ZipFile` already streams stored entries as archive
  windows. Deflated entries are inflated into a whole in-memory buffer. Its
  ZIP parser explicitly rejects ZIP64; it is not a general shared archive API.
- `guest/kl_ndk.c`: native `AAssetManager` currently opens extracted files.
  Its file-descriptor API always returns offset zero, and directory listing
  uses the host filesystem. Both need archive-aware implementations.
- `jni/kl_jni_android.c`: Java asset access uses the extracted assets root;
  native and Java asset roots are linked by `kl_jni_set_assets_dir`. Native
  host `fopen`/`stat` calls must be covered explicitly, since they do not pass
  through the guest's libc wrappers automatically.
- `libc/kl_libc.c`: `kl_guest_path_map` translates `<apk>/assets/...` to
  extracted paths, including Unity split-asset reads. An archive implementation
  must also recognize direct accesses under the configured assets root.
- `guest/kl_obbmap.c`: existing OBB support demonstrates virtual file windows,
  bounded reads and synthetic directory listings. Its semantics include
  UE4-specific paths and audio-bank basename matching, so APK assets should
  not be added by treating the APK as another OBB.
- `libc/kl_libc.c`: `klb_mmap` refuses OBB virtual descriptors with `ENODEV`.
  UE4's existing read fallback does not establish that Unity can tolerate the
  same failure. Descriptor duplication and stdio also need consistent handling.
- `guest/kl_driver.c`: the optional managed-name sampler derives an extracted
  `global-metadata.dat` path directly. Host-side readers need a shared asset
  resolver or an explicitly materialized file.

Threshold Runtime already passes independent APK, extracted-root and user-data
paths in `android/openbrush.c`. Writable guest storage is mapped separately in
Klepton. The default launcher currently creates `userdata` inside each run;
this is separate from the immutable asset design and must not become the asset
cache or be deleted as disposable archive data.

## Recommended first implementation

Introduce an opt-in APK asset mount shared by guest libc, native asset APIs and
Java asset APIs. Keep the current extracted-tree mode as the fallback.

1. Index the validated APK once. Resolve exact `assets/` paths and synthesized
   directories; reject traversal, malformed ranges, encrypted entries and
   unsupported encodings. Namespace the cache by APK hash and entry identity.
   Do not use OBB-style basename matching or search unrelated user paths.
2. Serve stored entries through bounded archive windows for `read`, `pread`,
   seeking and stdio. Directory queries and `stat` must agree with those reads.
   Cover duplicate descriptors and their shared file position; keep each open
   description's ownership and lifetime explicit.
3. Expose the real APK descriptor plus entry offset and length through
   `AAsset_openFileDescriptor` for stored entries. Preserve Android's failure
   behavior for compressed entries. This is different from pretending the
   guest's ordinary file descriptor is an unbounded APK descriptor.
4. Materialize a file on demand when a consumer needs unsupported access,
   particularly ordinary `mmap`, or random access to compressed contents.
   Use private, immutable cache files, atomic publication and synchronized
   creation. Bound cached bytes; retain active files until open descriptors and
   mappings release them. Reject writes to the mounted asset namespace rather
   than allowing a write to the archive through a virtual descriptor.
5. Retain extracted ARM64 libraries in asset-only mode; use the opt-in memory
   loader for combined mode. Retain decoded Android metadata in both modes.
   Keep all existing user-data paths, APK identity checks and OBB behavior.

Avoid returning an unaligned pointer from ordinary guest `mmap` merely by mapping
an earlier APK page: that would require changes to mapping, `munmap`, protection
and fixed-address semantics. A real-file fallback is a narrower first step.

## Validation before changing defaults

- Add native fixtures for stored/deflated/empty assets, concurrent readers,
  seek/EOF boundaries, directory enumeration, descriptor duplication, stdio,
  native asset descriptors, mappings and write rejection.
- Exercise malformed ZIP headers, ZIP64 policy, path escapes and cache
  invalidation on APK changes. Simulate interrupted or competing cache fills.
- Trace VRFS's guest and host-side asset opens and mappings against its current
  extracted-tree launch. Existing `kl_file_watch` hooks cover some opens and
  successful guest mappings but not every asset API or failed map attempt;
  supplement them rather than interpreting silence as no accesses.
- Build an isolated host and a new minimal VRFS tree. Run against the existing
  immutable APK and compare startup, scene loading, rendering and input with the
  known successful Zink/compositor-flip configuration.
- Measure persistent cache and peak temporary bytes after cold and warm runs.
  The 922 MB asset may need materialization if Unity maps it: do not promise
  the entire 1.07 GiB asset-tree saving before observing that behavior.
- Migrate an installed profile only after validation, retaining its prior tree
  until the replacement launch has been confirmed. No existing saves or assets
  were deleted during this investigation.
