# Credits and third-party notices

## Projects this is built on

- **VeRantyx** by Ag3497120 (MIT), <https://github.com/Ag3497120/VeRantyx>.
  `linux/` began as the `NativeARM` tree of VeRantyx's `native` branch as of
  11 October 2026: the native Half-Life: Alyx host, the glibc compatibility
  layer, SDL/audio shims, Steam bridge, OpenVR runtime and Klepton patch set.
  Its history is preserved in this repository. Licence:
  [linux/LICENSE.VeRantyx](linux/LICENSE.VeRantyx); its own notices:
  [linux/THIRD_PARTY_NOTICES.VeRantyx.md](linux/THIRD_PARTY_NOTICES.VeRantyx.md).
- **Klepton** by Max Thomas (shinyquagsire23) and contributors (MIT),
  <https://github.com/shinyquagsire23/Klepton>. The loader both guest layers run
  on. It is a separate checkout, not vendored here; `linux/klepton-patches/` is
  a patch set against it.

## Included third-party material

- `linux/vrruntime/openvr/`: OpenVR SDK headers, copyright Valve Corporation,
  BSD-3-Clause.
- `linux/vrruntime/hand_skeleton_alvr.inc`: hand-skeleton poses from ALVR,
  copyright polygraphene and alvr-org, MIT (text in the file).
- `android/angle/*.patch`: patches against ANGLE, which keeps its own
  BSD-3-Clause licence.

## Separate components, not included

Monado (`NikNakk/monado`, Boost), Mesa/KosmicKrisp (`NikNakk/mesa`, MIT),
xrizer (GPL-3.0-or-later; kept a separately built library), the OpenXR loader, ANGLE
and Klepton are built from their own repositories. Games, APKs, saves, Steam
and Meta content are the user's own local inputs and are never included.
