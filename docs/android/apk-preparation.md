# Local APK inspection and preparation

Threshold Runtime accepts local APK files. APK acquisition is external to the
runtime: no store login, account-token handling, library access or store download
client is included. The importer works with the file the user supplies, regardless
of which external tool obtained it. That does not establish rights to use the app.

## Shared importer

Threshold XR's **Import Quest APK…** presents the engine adapter's requirements,
including SourceVR campaign and retail content selection, then adds a successfully
prepared profile to the applications list.

The same runtime-owned workflow is available from the repository root:

```sh
python3 android/tools/quest_import.py --inspect --apk /path/to/app.apk
python3 android/tools/quest_import.py --apk /path/to/app.apk \
  --output /path/to/new-prepared-folder --id my-quest-app \
  --expected-sha256 SHA256_FROM_INSPECTION
```

Inspection needs Python 3. Preparation additionally needs apktool and its Java
runtime. On macOS, install apktool using `brew install apktool` after installing
[Homebrew](https://brew.sh/). Output directories must be new; failed preparation
removes its output and does not publish a profile.

For Unity APKs that declare an expansion, keep the matching
`main.<version-code>.<package>.obb` beside the APK and select the APK as usual.
Threshold XR and the CLI both discover that file automatically. On the command
line, use `--obb /path/to/main.<version-code>.<package>.obb` if the files are
in separate directories. The importer checks the filename and Unity build
GUID, then copies the OBB into the managed app and records its checksum.
The launcher checks the managed copy against that receipt and links it into
the run's `userdata/obb` directory. Import a fresh pair to update a previously
imported APK that did not include its expansion.

For SourceVR, add `--game hl2 --content "/path/to/Half-Life 2"` (or select `lostcoast`,
`ep1`, `ep2` or `portal`). Portal also needs `--portal-content "/path/to/Portal"`.
The adapter supports the hash-pinned SourceVR 0.1.28 APK. Keep retail folders
available: preparation links them instead of copying them.

The result includes an ordinary runtime profile, APK pin, managed APK copy,
decoded app tree and a preparation receipt. Pins identify bytes and provenance;
receipts record the adapter and content inputs. Neither asserts headset validation.

## Storage

New imports first try an APFS copy-on-write clone for the managed APK and OBB.
These are independent files: changing or deleting the original does not change
the installed copy. When cloning is unavailable (including across volumes), the
importer copies the bytes instead. The preparation receipt's `storage` field
records `clone` or `copy` for each archive. File sizes and ordinary `du` output
can count shared blocks more than once; they do not measure clone savings.

Unity preparation decodes a small metadata-only APK with apktool, then extracts
all assets and ARM64 libraries from the original APK. It omits DEX bytecode,
other native ABIs and unrelated archive entries from the prepared tree. The
original APK remains intact, with the same hash and launch-time verification.
SourceVR retains its separate native staging process.

These changes apply to new imports; existing installs are not rewritten or
deleted. Assets still need extraction because the current guest filesystem and
Unity metadata loader open them as ordinary files. Reading them directly from
the APK is available experimentally with `--apk-assets` and a separate
`APK_ASSETS=1` host build. It keeps only boot configuration, libraries and Android
metadata in the prepared tree; see [APK-backed assets](apk-backed-assets.md) for
the supported routes and limitations. The normal import mode still extracts all
assets.

`--apk-libraries` also omits the extracted ARM64 libraries and implies
`--apk-assets`. With the experimental host, libraries are decompressed into
temporary memory for Klepton's existing ELF loader. The APK remains available
and checksum-verified; decoded Android metadata and the small boot configuration
are retained. SourceVR uses verified aliases for its hashed native blobs and
runtime overlays; its retail content and writable saves remain separate. Both
routes require the APK-aware host. Existing profiles must be explicitly migrated;
the importer does not replace an existing installation or its saves.
See the [runtime import contract](../../README.md#quest-apk-import-and-preparation)
for schemas, adapter extension points and profile publication.

## Standalone Unity pin helper

The existing helper remains available for ARM64 Unity OpenXR APKs when only a pin
and optional decoded tree are needed:

```sh
python3 android/tools/quest_pin.py --apk /path/to/app.apk \
  --output /path/to/new-pin.json --app-root /path/to/new-app-tree \
  --target my-app --app 'My App'
```

It derives package/version metadata, validates the Unity OpenXR entry libraries,
computes local SHA-256 identities and writes `quest-preparation.json`. Its reported
headset command is a dry run; creating a pin does not launch the guest. Native apps
need their adapter's preparation instead.

Tests:

```sh
python3 -m unittest discover -s android/tools -p 'test_quest*.py'
```
