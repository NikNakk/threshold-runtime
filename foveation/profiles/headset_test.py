#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Run one user-operated PSVR2 profile comparison with isolated service/Wine state.

Requires a prepare_offscreen.py clone of the user's game prefix. Does not unload
or replace the installed service. --dry-run never starts Wine, launchd or hardware.
"""

import argparse
import json
import os
from pathlib import Path
import plistlib
import signal
import subprocess
import tempfile
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
CASES = {
    "off": (False, None, None),
    "fixed": (False, "smoothstep", None),
    "fixed-core": (False, "gaussian-core", 8.302764892578125),
    "fixed-gaussian": (False, "gaussian-clamped", 28.862548828125),
    "fixed-floor": (False, "gaussian-floor", 20.8811),
    "gaze": (True, "smoothstep", None),
    "gaze-core": (True, "gaussian-core", 8.4124755859375),
    "gaze-gaussian": (True, "gaussian-clamped", 20.96343994140625),
    "gaze-floor": (True, "gaussian-floor", 14.9073),
    "fb-fixed": (False, "fb-high", None),
    "fb-gaze": (True, "fb-high", None),
}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--case", choices=CASES, required=True)
    p.add_argument(
        "--appid",
        type=int,
        required=True,
        help="Installed Windows D3D11 Steam app; macOS Steam must be running",
    )
    p.add_argument(
        "--test-root", type=Path, default=ROOT / "build/headset-foveation-test"
    )
    p.add_argument("--bridge", type=Path, default=ROOT / "build/wine-xr-profile-build")
    p.add_argument(
        "--build", type=Path, default=ROOT / "build/monado-foveation-full-stack-arm64"
    )
    p.add_argument(
        "--runtime",
        type=Path,
        default=ROOT
        / "build/monado-foveation-full-stack-x86_64/openxr_monado-dev.json",
    )
    p.add_argument(
        "--game-tools", type=Path, default=Path.home() / "Code/macOS-wine-xr"
    )
    p.add_argument(
        "--xrizer", type=Path, default=Path.home() / "Windows/openvr-runtimes/xrizer"
    )
    p.add_argument(
        "--service-template",
        type=Path,
        default=Path.home()
        / "Library/LaunchAgents/org.freedesktop.monado.service.plist",
    )
    p.add_argument("--output", type=Path, required=True)
    p.add_argument(
        "--sigma",
        type=float,
        help="Override reference sigma; defaults fit PSVR2 packed 140%%, not necessarily this game",
    )
    p.add_argument(
        "--quiet",
        action="store_true",
        help="Disable map traces for qualitative/performance comparisons after checking activation",
    )
    p.add_argument(
        "--audit-start-frame",
        type=int,
        help="Log three DXMT frame layouts, for example 2400; omit for comparisons",
    )
    p.add_argument("--dry-run", action="store_true")
    p.add_argument("game_arguments", nargs=argparse.REMAINDER)
    a = p.parse_args()
    if a.audit_start_frame is not None and a.audit_start_frame < 0:
        p.error("--audit-start-frame must be nonnegative")
    for name in [
        "test_root",
        "bridge",
        "build",
        "runtime",
        "game_tools",
        "xrizer",
        "service_template",
        "output",
    ]:
        setattr(a, name, getattr(a, name).expanduser().resolve())
    wine = a.test_root / "wine"
    prefix = a.test_root / "prefix"
    service = a.build / "src/xrt/targets/service/monado-service"
    game_arguments = (
        a.game_arguments[1:] if a.game_arguments[:1] == ["--"] else a.game_arguments
    )
    command = [
        str(a.game_tools / "scripts/run-windows-game.zsh"),
        str(a.appid),
    ] + game_arguments
    required = [
        a.test_root / "preparation.json",
        wine / "bin/wine",
        prefix / "system.reg",
        service,
        a.runtime,
        a.bridge / "x86_64-windows/wineopenxr.dll",
        a.bridge / "x86_64-unix/wineopenxr.so",
        wine / "lib/wine/x86_64-windows/lsteamclient.dll",
        prefix / "drive_c/windows/system32/lsteamclient.dll",
        a.xrizer / "openxr_loader.dll",
        Path(command[0]),
        a.service_template,
    ]
    for f in required:
        if not f.is_file():
            p.error(f"Missing prerequisite: {f}")
    if (
        not (a.xrizer / "bin/vrclient_x64.dll").is_file()
        and not (a.xrizer / "bin/win64/vrclient_x64.dll").is_file()
    ):
        p.error(f"Missing xrizer vrclient_x64.dll under {a.xrizer}")
    with a.service_template.open("rb") as f:
        template = plistlib.load(f)
    service_env = {
        k: str(v)
        for k, v in template.get("EnvironmentVariables", {}).items()
        if not k.startswith(("SIMULATED_", "XRT_SIMULATED_"))
    }
    tracked, shape, sigma = CASES[a.case]
    if a.sigma is not None:
        import math

        if (
            shape not in ["gaussian-clamped", "gaussian-floor", "gaussian-core"]
            or not math.isfinite(a.sigma)
            or not 0.25 <= a.sigma <= 180
        ):
            p.error("--sigma requires a Gaussian case and .25..180 degrees")
        sigma = a.sigma
    plan = {
        "case": a.case,
        "appid": a.appid,
        "test_root": str(a.test_root),
        "service": str(service),
        "runtime": str(a.runtime),
        "bridge": str(a.bridge),
        "command": command,
        "output": str(a.output),
        "shape": shape,
        "audit_start_frame": a.audit_start_frame,
        "sigma_degrees": sigma,
        "sigma_fit_note": "Reference packed-stereo PSVR2 140% fit; actual app extent/layout may differ.",
        "service_settings": {
            k: service_env.get(k, "runtime default")
            for k in [
                "XRT_MACOS_REFRESH_RATE_HZ",
                "XRT_MACOS_PRESENTER",
                "XRT_COMPOSITOR_COMPUTE",
                "XRT_MACOS_CLIENT_COMPOSITOR",
                "PSVR2_CAMERA_STREAMS",
            ]
        },
        "hardware_run_by_user": True,
    }
    if a.dry_run:
        print(json.dumps(plan, indent=2))
        return 0
    if (
        subprocess.run(
            ["pgrep", "-x", "monado-service"], capture_output=True
        ).returncode
        == 0
    ):
        p.error(
            "A monado-service is running. Close XR apps and unload the installed LaunchAgent first; see the test instructions."
        )
    a.output.mkdir(parents=True, exist_ok=False)
    (a.output / "manifest.json").write_text(json.dumps(plan, indent=2) + "\n")
    label = "org.freedesktop.monado.foveation-test." + uuid.uuid4().hex[:12]
    with tempfile.TemporaryDirectory(prefix="foveation-headset-") as temp:
        service_env.update(
            XRT_NO_STDIN="1",
            XDG_RUNTIME_DIR=temp,
            XRT_MACOS_METAL_IPC_SERVICE_NAME=label,
            SIMULATED_ENABLE="0",
            XRT_COMPOSITOR_FORCE_DEBUG_IMAGE="0",
            XRT_COMPOSITOR_NULL="0",
            XRT_MACOS_PREVENT_DISPLAY_SLEEP="1",
            PSVR2_TIMING_TRACE="1",
            PSVR2_TIMING_TRACE_FULLY_BUFFERED="1",
            PSVR2_TIMING_TRACE_DIR=str(a.output),
        )
        env = {
            k: v
            for k, v in os.environ.items()
            if not k.startswith(
                (
                    "MWXR_",
                    "DXMT_",
                    "XRT_",
                    "PSVR2_",
                    "SIMULATED_",
                    "TF_PROVIDER_",
                    "OXR_",
                    "DYLD_",
                )
            )
            and k
            not in [
                "XR_RUNTIME_JSON",
                "IPC_IGNORE_VERSION",
                "WINEDLLOVERRIDES",
                "WINEPREFIX",
                "WINEDLLPATH",
                "WINESERVER",
                "WINEARCH",
                "VK_DRIVER_FILES",
                "VK_ICD_FILENAMES",
            ]
        }
        env.update(service_env)
        env.update(
            WINEPREFIX=str(prefix),
            WINEARCH="win64",
            WINESERVER=str(wine / "bin/wineserver"),
            DYLD_FALLBACK_LIBRARY_PATH=f"{wine}/lib/wine/x86_64-unix:{wine}/lib",
            MWXR_IN_PROCESS_WINE=str(wine),
            MWXR_IN_PROCESS_PREFIX=str(prefix),
            MWXR_IN_PROCESS_BUILD=str(a.bridge),
            MWXR_NATIVE_RUNTIME_JSON=str(a.runtime),
            MWXR_XRIZER_ROOT=str(a.xrizer),
            GAME_PREFIX="rig",
            GAME_LOG_DIR=str(a.output / "game"),
            MWXR_DESKTOP_MIRROR="window",
            MWXR_FOVEATION_TRACE="0" if a.quiet else "1",
            MWXR_DXMT_FRAME_BOUNDARY="1",
        )
        if a.audit_start_frame is not None:
            env.update(
                DXMT_LAYOUT_AUDIT="1",
                DXMT_LAYOUT_AUDIT_START_FRAME=str(a.audit_start_frame),
                DXMT_LAYOUT_AUDIT_FRAME_COUNT="3",
                DXMT_LOG_LEVEL="info",
            )
        if shape:
            env.update(
                MWXR_FOVEATION_PROVIDER=(
                    "monado" if a.case.startswith("fb-") else "monado-angular"
                ),
                MWXR_GAZE_FOVEATION="0.3,12,27,2",
                MWXR_GAZE_FOVEATION_FIXED="0" if tracked else "1",
                DXMT_RATE_MAP_POSITION="1",
                DXMT_RATE_MAP_READ="1",
                DXMT_STAY_WARPED="external",
                DXMT_RATE_MAP_ATTACHMENT_PROBE="1",
                DXMT_RATE_MAP_RESOURCE_READ="1",
            )
            if not a.case.startswith("fb-"):
                env["MWXR_ANGULAR_PROFILE"] = shape
            if sigma is not None:
                env["MWXR_ANGULAR_SIGMA_DEGREES"] = str(sigma)
        plist = Path(temp) / "service.plist"
        plist.write_bytes(
            plistlib.dumps(
                dict(
                    Label=label,
                    ProgramArguments=[str(service)],
                    EnvironmentVariables=service_env,
                    MachServices={label: True},
                    RunAtLoad=True,
                    ProcessType="Interactive",
                    StandardOutPath=str(a.output / "service.log"),
                    StandardErrorPath=str(a.output / "service.log"),
                )
            )
        )
        domain = f"gui/{os.getuid()}"
        subprocess.run(["launchctl", "bootstrap", domain, str(plist)], check=True)
        child = None
        try:
            deadline = time.monotonic() + 20
            while not (Path(temp) / "monado_comp_ipc").exists():
                if time.monotonic() > deadline:
                    raise RuntimeError(
                        "No candidate service socket; inspect service.log"
                    )
                time.sleep(0.1)
            if "Debug image target used" in (a.output / "service.log").read_text():
                raise RuntimeError(
                    "No physical headset presentation; refusing offscreen fallback"
                )
            print(
                f"Headset case {a.case}; close the game to finish. Logs: {a.output}",
                flush=True,
            )
            with (a.output / "launcher.log").open("w") as log:
                child = subprocess.Popen(
                    command,
                    env=env,
                    stdout=log,
                    stderr=subprocess.STDOUT,
                    start_new_session=True,
                )
                result = child.wait()
            (a.output / "summary.json").write_text(
                json.dumps(
                    {
                        "client_exit": result,
                        "headset_requested": True,
                        "case": a.case,
                        "acceptance": "Requires user observations; process exit is not a visual pass",
                    },
                    indent=2,
                )
                + "\n"
            )
            return result
        except KeyboardInterrupt:
            return 130
        finally:
            try:
                if child is not None and child.poll() is None:
                    try:
                        os.killpg(child.pid, signal.SIGTERM)
                    except ProcessLookupError:
                        pass
                    try:
                        child.wait(timeout=15)
                    except subprocess.TimeoutExpired:
                        # Always target the private test prefix, never ~/.wine.
                        subprocess.run(
                            [str(wine / "bin/wineserver"), "-k"],
                            env=env,
                            timeout=10,
                            check=False,
                        )
                        child.wait(timeout=10)
            finally:
                subprocess.run(
                    ["launchctl", "bootout", domain, str(plist)],
                    timeout=10,
                    check=False,
                )


if __name__ == "__main__":
    raise SystemExit(main())
