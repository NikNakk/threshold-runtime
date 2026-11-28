# Shared runtime packages

Package management now belongs to **Threshold XR**. Its Components → Shared Builds UI
and `bin/threshold-packages` CLI share one backend for local snapshots, release imports,
selection, app exceptions, pins and bounded retention.

See [Threshold XR’s shared-package workflow](https://github.com/NikNakk/threshold-xr/blob/main/docs/shared-packages.md).

This repository owns native host builds, APK preparation, guest launch validation and
run records. `launch/package_backend.py` is a read-only client of the app-owned resolver
and usage lease. `bin/threshold-stack` and the legacy `package_store` import delegate to
Threshold XR for compatibility; they contain no package-management implementation.

Build incrementally here, then capture the changed components with Threshold XR’s CLI.
`THRESHOLD_PACKAGE_MANAGER` selects its helper explicitly; otherwise the runtime discovers
the installed app-support helper or the development checkout. Selected package hashes,
resolved paths, app exception reasons and source provenance remain recorded in each run.

`release/build-native-hosts.sh` builds both hosts from pinned dependency inputs and stages
the launcher and preparation tools. Threshold XR’s release tooling packages that prefix
as `threshold-runtime-<version>-macos-arm64.tar.xz`. User profiles, APKs and saves are excluded.
