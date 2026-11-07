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

## Licence

MIT, see [LICENSE](LICENSE). Files with their own notices keep them.
