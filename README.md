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
| `android/` | Android/Quest guests (`quest_host`): NDK/JNI, GLES over Metal through ANGLE, OpenXR bridge, app preparation and pin tools. Runs SourceVR (Half-Life 2), Open Brush and Open Blocks. |
| `docs/android/` | Android bring-up, rendering, input and per-app notes. |

Application-specific fixes still live beside the generic code: the Alyx query
repair is `linux/host/kl_query_*` (built only with `HOST_MODE=query-compat`),
and per-app pins and preparation are in `android/`.

## Components it needs

| Component | Repository |
| --- | --- |
| Klepton | separate checkout (`KL=` when building) |
| Monado | `NikNakk/monado` |
| Mesa / KosmicKrisp Vulkan driver | `NikNakk/mesa` (private) |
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
`python3 launch/test_threshold_run.py` and `launch/test_run_report.py`.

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
adopt installed host, OpenXR loader, graphics and ANGLE components. Otherwise the
usual workspace defaults apply. Missing components are reported by the runner's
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

Threshold XR can export `threshold-xr/launch-stack-1` and select it through
`THRESHOLD_LAUNCH_STACK`, or pass `--stack /path/to/file.json` to threshold-run.
`--list --json` and launches use the same managed xrizer/KosmicKrisp/loader paths;
hosts, ANGLE and game data remain the profile's adopted local components. Explicit
`--component` overrides remain available for developer runs. The selected stack's
identity and provenance are included in the run report alongside actual file hashes.

The service is discovered from its LaunchAgent. Selected clients must embed the stack's
Monado build tag and match the installed service; selecting a stack does not restart,
install or activate a service. A missing or corrupt selected configuration is an error,
not a fallback to workspace dependencies. Steam Play's native Alyx route can use this
same `--stack`/profile contract and stop/status behavior.

The local application defaults use `build/kk-integration-20261115` for KosmicKrisp,
`build/host-threshold-692340b-klepton-da9e31f/alyx_host` for Alyx's Klepton host,
and `build/quest-mvp/quest_host` for the patched Quest host. Threshold XR reads
these paths through `threshold-run --list --json`; new Quest imports adopt the
same defaults. Alyx's former host/driver pair remains available with
`--components legacy`. The installed Monado service keeps its own driver path.

Android launches and newly imported GLES apps default to Mesa Zink over
KosmicKrisp, with zero-copy runtime-image import. VRFS also selects the matching
`monado-clean-fblayout` client for compositor flips. Use
`--env QXR_ZINK_ZERO_COPY=0` for the copy fallback, or
`--env KL_GLFB_BACKEND=angle --env KL_ANGLE_DIR=/path/to/angle` for ANGLE.
