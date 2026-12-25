# threshold-runtime

Runs Linux ARM64 and Android (Quest) VR applications natively on Apple Silicon
macOS, with Monado as the OpenXR runtime and a PS VR2 as the headset. It is
the guest-application layer under Threshold XR.

It is built on [Klepton](https://github.com/shinyquagsire23/Klepton), and its
Linux layer started from [VeRantyx](https://github.com/Ag3497120/VeRantyx)'s
`native` branch. See [NOTICE.md](NOTICE.md) for credits.

## Layout

| Path | Contents |
| --- | --- |
| `linux/` | Linux ARM64 guests: the native host (`host/`), glibc/SDL/Steam shims, launcher (`scripts/launch_xrizer.py`), OpenVR runtime and Klepton patches. Currently runs Half-Life: Alyx. |
| `android/` | Android/Quest guests (`quest_host`): NDK/JNI, GLES over Vulkan through Zink, OpenXR bridge, app preparation and pin tools. Runs SourceVR (Half-Life 2), Open Brush and Open Blocks. |
| `docs/android/` | Android bring-up, rendering, input and per-app notes. |
| `steam-tool/` | Starts Linux and Android versions of supported games from Steam's Play button; see [its README](steam-tool/README.md). |
| `foveation/` | Pinned shared-library dependency, experimental KK/DXMT adapters and offscreen checks; see [integration notes](foveation/README.md). |

Half-Life: Alyx has its own folder, [`linux/alyx/`](linux/alyx/README.md): the
query repair (built only with `HOST_MODE=query-compat`) and its support libraries.
Android pins and preparation are in `android/`.

## Components it needs

| Component | Repository |
| --- | --- |
| Klepton | separate checkout (`KL=` when building) |
| Monado | `NikNakk/monado` |
| Mesa / KosmicKrisp Vulkan driver | `NikNakk/mesa` (private) |
| Shared foveation helpers (optional experimental path) | [`NikNakk/threshold-foveation`](https://github.com/NikNakk/threshold-foveation) (private), pinned in `foveation/dependency.json` |
| xrizer (Linux OpenVR apps) | separate checkout; GPL-3.0-or-later |
| OpenXR SDK and loader, ANGLE, `ld.lld` | upstream |

Builds, app trees, APKs and run output currently live in the alyx-native
workspace. Scripts read its location from `THRESHOLD_WORKSPACE` (default
`~/Code/alyx-native`).

## Build

```sh
# Linux host for Half-Life: Alyx, as play uses it
make -C linux/host HOST_MODE=query-compat VR_RUNTIME=xrizer \
  KL="$THRESHOLD_WORKSPACE/workspace/klepton-application-gaze" \
  OUT="$THRESHOLD_WORKSPACE/build/host-query-compat-<date>"

# Android host
make -C android check -j6
```

See [linux/README.md](linux/README.md) and [android/README.md](android/README.md).

## Running applications

Each application is a profile, `profiles/<id>.json`, and one command runs any of them on the
installed Monado service:

```sh
bin/threshold-run --list                       # profiles, and whether their components exist
bin/threshold-run alyx --dry-run               # checks and launch plan; starts nothing
bin/threshold-run sourcevr --set scale=60      # run; parameters with --set
bin/threshold-run alyx --components previous -- +load quick   # app arguments only after --
```

On macOS, use either command to check a launch without starting a guest or creating a run
folder. The runner prefers the saved user profiles when present. Set `THRESHOLD_PROFILES`
to check a different directory.

```sh
bin/threshold-run --check-all --json
bin/threshold-run alyx --dry-run
```

`--check-all` checks each profile with its defaults. It exits with 0 for a clean check,
1 for profile problems or 2 for an invocation error. The JSON array includes each profile's
`problems` and `dependency_resolution`. This report identifies the stack and each component's
resolved path and source. Use `--dry-run` to inspect one launch with custom options.

For older profiles requiring the original workspace KosmicKrisp ICD, the runner checks the
selected driver's path when the shared stack supplies `kk_icd`. Only the exact legacy default
is substituted. Custom paths and unmanaged profiles keep their configured requirement.

The Alyx template records `XRT_MACOS_WSI_PASSTHROUGH` from Monado. Existing profiles
that require `0` keep that constraint. With a graphics compositor supporting WSI passthrough
and the single-loader packaging fix, test the new template using
`bin/threshold-run profiles/alyx.json --dry-run` before updating a saved profile.

A profile (schema `threshold-runtime/app-profile-1`) gives the guest type (`linux` or
`android`), its components and alternative `component_sets`, `parameters`, `environment`,
arguments, the installed Monado settings it needs (`monado.requires`) and copies into the app
(`monado.mirror`), files to restore after the run, processes it needs, and whether to record
the session. Values can use `${workspace}`, `${runtime}`, `${home}`, `${run}`,
`${component.NAME}`, `${param.NAME}`, `${env.NAME:-default}`, `${monado.runtime_json}`,
`${monado.ipc_dir}` and `${vulkan.loader}`.

Everything from a run goes into one folder (default `<workspace>/runs/<id>-<UTC time>`):
`game.log`, `run.json` (components with hashes, environment, command, result), the session
recording, hard links to the service's timing traces and the service log for the run.
`--status-file PATH` appends JSON-lines events (`started`, `stopping`, `exited` with
`exit_code`, `signal`, `stopped_by` and `crashed`; `problems` when checks fail), which is how
Threshold XR follows a launch. `launch/run_report.py RUN` summarises frame timing, against the
profile's `report_reference` when it has one.

Profiles: `alyx` (the same environment and arguments as alyx-native's `./play`, which now calls
it), `sourcevr`, `openbrush` and `openblocks` (the Quest pins in `android/`; the render scale is
set client-side with `OXR_VIEWPORT_SCALE_PERCENTAGE`). Tests:
`python3 launch/test_threshold_run.py`, `launch/test_steam_install.py`,
`launch/test_save_backup.py` and `launch/test_run_report.py`.

### What still comes from alyx-native

Builds, app trees, APKs, the Alyx game root and runs live in the workspace
(`THRESHOLD_WORKSPACE`, default `~/Code/alyx-native`), so profiles point into it. Code that still
reaches into it: `android/run-headset.py` (the older Quest headset path) starts its temporary
Monado service with alyx-native's `kk-tests/with-matching-monado-headset.py`, and
`android/run-render.py` uses a script from the Monado checkout in the workspace. The Quest
profiles replace `run-headset.py` once they have run on the headset.

## Quest APK import and preparation

`android/tools/quest_import.py` is the shared import boundary for the desktop UI and
command-line callers. APK acquisition is external: the runtime accepts local files and
does not include store sign-in, account-token handling, library enumeration or store
download clients. See [local APK preparation](docs/android/apk-preparation.md). It inspects APK identity, ARM64/other ABI evidence, engine and
XR libraries without apktool or Java. Preparing a supported APK requires Python 3,
Java (for apktool) and apktool (`brew install apktool` on macOS).

```sh
python3 android/tools/quest_import.py --inspect --apk /path/to/app.apk
# Use the SHA-256 returned by inspection. Output must be a new folder.
python3 android/tools/quest_import.py --apk /path/to/app.apk \
  --output /path/to/prepared-app --id my-quest-app --expected-sha256 <inspection-sha256>
# SourceVR additionally needs the campaign and its installed retail content:
python3 android/tools/quest_import.py --apk /path/to/SourceVR-0.1.28.apk \
  --output /path/to/prepared-sourcevr --id sourcevr-hl2-local \
  --expected-sha256 <inspection-sha256> --game hl2 --content "/path/to/Half-Life 2"
```

The ordered adapters currently cover ARM64 Unity OpenXR and the hash-pinned SourceVR
0.1.28 release. SourceVR uses its existing native preparer; `--game` selects `hl2`,
`lostcoast`, `ep1`, `ep2` or `portal`. Portal also needs `--portal-content /path/to/Portal`.
Content is linked rather than copied; missing retail folders or `gameinfo.txt` fail
preparation. SourceVR's apktool cache stays inside the import output. Other SourceVR
releases are detected but require an updated adapter/pin. Unreal, other native apps,
non-OpenXR Unity and unknown APKs are inspected with an unsupported explanation;
engine detection never asserts runtime compatibility.

The JSON contracts are versioned independently:

- `threshold-runtime/apk-inspection-1`: identity, SHA-256, engine evidence, selected
  adapter, support problems, warnings, dependencies and game/content requirements.
- Existing pins: identity of the exact APK bytes and provenance, retained unchanged
  for known releases. Local Unity pins remain locally computed identities.
- `threshold-runtime/apk-preparation-1`: adapter, input identity, campaign/content
  locations and output paths; saved as `preparation.json` beside `inspection.json`,
  `pin.json`, the managed APK and decoded `app/` tree.
- Existing `threshold-runtime/app-profile-1`: runnable configuration, written to
  `profile.json`. Profiles refer to the preparation receipt but remain compatible
  with the existing runner. The caller publishes this file into its profile catalog
  only after the whole operation succeeds.

`--components-json /path/to/components.json` accepts a string-to-path dictionary to
select explicit component overrides. Otherwise new profiles inherit the shared
native stack, with central workspace defaults when no stack is selected. Missing components are reported by the runner's
normal checks; preparation can succeed before launch dependencies are installed.
Preparation refuses to replace an existing output folder and removes its new
output on failure. It rechecks the copied APK against the inspected SHA-256.
It never launches the guest or sets headset validation to true.

Add engine adapters to `ADAPTERS` in `quest_import.py`. Keep package-specific
exceptions ahead of general engines, and reuse existing preparers rather than
moving staging rules into the desktop app. The old `quest_pin.py`,
`prepare-openbrush.py` and `prepare-sourcevr.py` entry points remain supported.
Tests: `python3 -m unittest discover -s android/tools -p 'test_quest*.py'`.

## Licence

MIT, see [LICENSE](LICENSE). Files with their own notices keep them.

## Managed dependency stacks

Native Android and Linux apps inherit one shared, updatable runtime stack.
Threshold XR owns the shared package store and its `bin/threshold-packages` CLI.
This repository’s `bin/threshold-stack` delegates to that backend for compatibility.
The backend snapshots incremental runtime outputs, reuses unchanged packages and
manages selection, pins and retention. See [local package workflow](docs/local-packages.md) for
incremental updates, per-app exceptions, provenance, rollback and retention.

The runner records stack/package identities and actual component hashes in each
run. Selected clients must match the installed Monado service; selecting a stack
does not install or restart the service. Profiles retain app content and settings,
with explicit developer overrides available through `--component` and `--components`.

Android GLES launches default to Mesa Zink over KosmicKrisp with zero-copy
runtime-image import. Use `--env QXR_ZINK_ZERO_COPY=0` for the copy fallback, or
`--env KL_GLFB_BACKEND=angle --env KL_ANGLE_DIR=/path/to/angle` for ANGLE.

### Native release build provenance

`release/build-native-hosts.sh` writes `build-provenance.json` into the release prefix. Its
versioned JSON records the Klepton and OpenXR SDK source mode (`fetched` or `explicit`) and Git
commit. When Klepton was fetched at the pinned revision, it also records SHA-256 hashes for the
local Klepton patch and Linux patch tree. The record contains only build metadata.
