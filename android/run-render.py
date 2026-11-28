#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Run the real Vulkan fixture in an isolated, offscreen Monado service."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import zipfile
from check_render import check
from check_openbrush import check_openbrush, check_unity_app, check_native_app
import xml.etree.ElementTree as ET
import socket
from remote_input import run_client
from check_input import check_input
from stage_reset import run_stage_reset
from recenter_check import run_recenter

HERE = Path(__file__).resolve().parent
# Builds, app trees, APKs and runs live in the workspace (THRESHOLD_WORKSPACE).
ROOT = Path(os.environ.get('THRESHOLD_WORKSPACE', Path.home() / 'Code/alyx-native')).expanduser().resolve()


def main():
    if sys.argv[1:] == ['client']:
        binary = Path(os.environ['QXR_BINARIES'])
        if os.environ['QXR_RUN_MODE'] == 'native':
            command = [str(binary / ('input-native' if os.environ.get('QXR_REMOTE_INPUT') == '1' else 'render-native'))]
        elif os.environ['QXR_RUN_MODE'] == 'openbrush':
            command = [str(binary / 'quest_host'), '--loader', os.environ['QXR_OPENXR_LOADER'],
                       '--openbrush', os.environ['QXR_APP_ROOT'], '--apk', os.environ['QXR_APK'],
                       '--userdata', os.environ['QXR_USERDATA']]
        elif os.environ['QXR_RUN_MODE'] == 'native-app':
            command = [str(binary / 'quest_host'), '--loader', os.environ['QXR_OPENXR_LOADER'],
                       '--native-app', os.environ['QXR_APP_TARGET'], os.environ['QXR_APP_ROOT'],
                       '--apk', os.environ['QXR_APK'], '--userdata', os.environ['QXR_USERDATA']]
        elif os.environ['QXR_RUN_MODE'] == 'unity-app':
            command = [str(binary / 'quest_host'), '--loader', os.environ['QXR_OPENXR_LOADER'],
                       '--unity-app', os.environ['QXR_APP_TARGET'], os.environ['QXR_APP_ROOT'],
                       '--apk', os.environ['QXR_APK'], '--userdata', os.environ['QXR_USERDATA']]
        else:
            guest = 'input-guest.so' if os.environ.get('QXR_REMOTE_INPUT') == '1' else \
                'render-gles-guest.so' if os.environ.get('QXR_GRAPHICS') == 'gles' else 'render-guest.so'
            command = [str(binary / 'quest_host'), '--loader', os.environ['QXR_OPENXR_LOADER'],
                       '--fixture', str(binary / guest)]
        if os.environ.get('QXR_RECENTER_LIBRARY'):
            return run_recenter(command, int(os.environ['REMOTE_PORT']), Path(os.environ['QXR_RECENTER_LIBRARY']),
                                Path(os.environ['QXR_RECENTER_JOURNAL']),
                                stage_only=os.environ.get('QXR_RECENTER_STAGE_ONLY') == '1')
        if os.environ.get('QXR_STAGE_RESET_LIBRARY'):
            return run_stage_reset(command, Path(os.environ['QXR_STAGE_RESET_LIBRARY']),
                                   Path(os.environ['QXR_STAGE_RESET_JOURNAL']))
        if os.environ.get('QXR_REMOTE_INPUT') == '1':
            return run_client(command, int(os.environ['REMOTE_PORT']), Path(os.environ['QXR_REMOTE_JOURNAL']),
                              app=os.environ['QXR_RUN_MODE'] == 'openbrush', neutral=os.environ.get('QXR_REMOTE_NEUTRAL') == '1')
        try:
            bound = 35 if os.environ['QXR_RUN_MODE'] != 'native-app' else int(os.environ['QXR_APP_SECONDS']) + 45
            return subprocess.run(command, check=False, timeout=bound).returncode
        except subprocess.TimeoutExpired:
            print('quest: bounded client timeout; this is a failed probe', flush=True)
            return 124
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--layout', choices=['array', 'separate'], default='array')
    parser.add_argument('--native-control', action='store_true')
    parser.add_argument('--graphics', choices=['vulkan', 'gles'], default='vulkan',
                        help='Fixture graphics API; gles runs Klepton ANGLE over the host XR_KHR_metal_enable')
    parser.add_argument('--angle', type=Path, default=Path.home() / 'Code/chromium/src/out/angle-quest-host',
                        help='Directory holding the ANGLE libEGL.dylib/libGLESv2.dylib for --graphics gles')
    parser.add_argument('--openbrush-root', '--app-root', type=Path, help='Decoded app tree: run a bounded Unity startup probe instead of the render fixture')
    parser.add_argument('--apk', type=Path, help='APK matching --openbrush-root')
    parser.add_argument('--pin', type=Path, default=Path(__file__).with_name('openbrush-mvp.json'),
                        help='Pinned app release; a non-Open Brush pin runs the generic Unity startup probe')
    parser.add_argument('--app-frames', type=int, default=600)
    parser.add_argument('--app-seconds', type=int, default=40, help='Looper deadline for a native (NativeActivity) pin')
    parser.add_argument('--scale', type=int, default=20, help='Monado per-eye image scale percentage (default 20)')
    parser.add_argument('--simulated-gaze', action='store_true',
                        help='Enable the opt-in synthetic eye input in a patched simulated Monado service')
    parser.add_argument('--simulated-gaze-loss', action='store_true',
                        help='Periodically interrupt synthetic tracking (requires --simulated-gaze)')
    parser.add_argument('--remote-devices', action='store_true',
                        help="Use Monado's remote test controllers (idle, no scripted input) so apps draw their hands")
    parser.add_argument('--remote-input', action='store_true', help='Use real Monado remote test controllers with scripted inputs')
    parser.add_argument('--neutral-input', action='store_true', help='Keep remote app controls neutral for a matched control')
    parser.add_argument('--trace-spaces', action='store_true', help='Log native reference-space creation, change events and submitted spaces')
    parser.add_argument('--stage-reset', action='store_true', help='Inject an offscreen stage change and verify Open Brush keeps submitting STAGE')
    parser.add_argument('--recenter', action='store_true',
                        help='Move the remote head twice and recenter like the PS VR2 Options hold; any pinned app')
    parser.add_argument('--stage-only-control', action='store_true',
                        help='With --recenter: move STAGE only (the old Options hold) as a control')
    parser.add_argument('--build', type=Path, default=ROOT / 'build/monado-upstream-clean-desktop')
    parser.add_argument('--binaries', type=Path, default=ROOT / 'build/quest-mvp')
    parser.add_argument('--loader', type=Path, default=Path('/usr/local/lib/libopenxr_loader.dylib'))
    parser.add_argument('--vulkan', type=Path, default=Path('/opt/homebrew/lib/libvulkan.1.dylib'))
    parser.add_argument('--icd', type=Path, default=Path('/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json'))
    args = parser.parse_args()
    if args.simulated_gaze_loss and not args.simulated_gaze:
        parser.error('--simulated-gaze-loss requires --simulated-gaze.')
    if bool(args.openbrush_root) != bool(args.apk) or (args.openbrush_root and args.native_control):
        parser.error('--openbrush-root requires --apk and cannot use --native-control')
    if not 1 <= args.app_frames <= 1800:
        parser.error('--app-frames must be between 1 and 1800')
    if args.neutral_input and not (args.remote_input and args.openbrush_root):
        parser.error('--neutral-input requires --remote-input and --openbrush-root')
    if args.stage_reset and (not args.openbrush_root or args.remote_input or args.app_frames < 900):
        parser.error('--stage-reset requires Open Brush, at least 900 callbacks and simulated input')
    if args.recenter and (not args.openbrush_root or args.remote_input or args.stage_reset or args.app_frames < 1000):
        parser.error('--recenter needs an app, at least 1000 callbacks, and no other input or stage mode')
    if args.stage_only_control and not args.recenter:
        parser.error('--stage-only-control requires --recenter')
    if args.graphics == 'gles' and (args.native_control or args.remote_input):
        parser.error('--graphics gles has no native control or input modes')
    output = args.output.resolve()
    if output.exists():
        parser.error('Use a new output directory to preserve each run.')
    build, binaries = args.build.resolve(), args.binaries.resolve()
    required = [args.loader.resolve(), args.vulkan.resolve(), args.icd.resolve(),
                build / 'openxr_monado-dev.json', build / 'src/xrt/targets/service/monado-service',
                binaries / 'quest_host']
    control_library = build / 'src/xrt/targets/libmonado/libmonado.dylib'
    if args.stage_reset or args.recenter:
        required.append(control_library)
    pin = json.loads(args.pin.read_text())
    native = pin.get('kind') == 'native'
    if native and args.graphics != 'gles':
        parser.error('Native pins render with GLES; pass --graphics gles.')
    if args.openbrush_root:
        app_root = args.openbrush_root.resolve()
        entry = 'lib/arm64-v8a/liblauncher.so' if native else 'lib/arm64-v8a/libmain.so'
        main_library = app_root / entry
        if not main_library.is_file() and os.environ.get('QXR_APK_LIBRARIES') == '1':
            apk_entry = entry
            try:
                aliases = app_root / 'apk-aliases.tsv'
                if native and aliases.is_file():
                    for line in aliases.read_text().splitlines():
                        destination, _, source = line.partition('\t')
                        if destination == entry:
                            apk_entry = source
                            required.append(aliases)
                            break
                with zipfile.ZipFile(args.apk.resolve()) as apk:
                    apk.getinfo(apk_entry)
            except (OSError, KeyError, zipfile.BadZipFile):
                parser.error(f'APK-backed probe needs {apk_entry} in the APK.')
        else:
            required.append(main_library)
        required += [args.apk.resolve(), app_root / 'AndroidManifest.xml', app_root / 'apktool.yml',
                     app_root / ('quest-env' if native else 'assets/bin/Data/boot.config')]
    if args.graphics == 'gles':
        if os.environ.get('KL_GLFB_BACKEND') == 'zink':
            zink_dir = os.environ.get('KL_ZINK_DIR')
            if not zink_dir:
                parser.error('KL_GLFB_BACKEND=zink requires KL_ZINK_DIR.')
            zink = Path(zink_dir).resolve()
            for name, subdir in (('libEGL.dylib', 'src/egl'),
                                 ('libGLESv2.dylib', 'src/mesa/glapi/es2api')):
                build_library = zink / subdir / name
                required.append(build_library if build_library.is_file() else zink / name)
        else:
            required += [args.angle.resolve() / 'libEGL.dylib', args.angle.resolve() / 'libGLESv2.dylib']
        if not args.openbrush_root:
            required.append(binaries / 'render-gles-guest.so')
    elif not args.openbrush_root:
        required += [binaries / ('input-guest.so' if args.remote_input else 'render-guest.so'),
                     binaries / ('input-native' if args.remote_input else 'render-native')]
    for path in required:
        if not path.is_file():
            parser.error(f'Missing prerequisite: {path}; build render-fixtures first.')
    target = pin.get('target', 'openbrush')
    generic = target != 'openbrush'
    if generic and (not args.openbrush_root or args.remote_input or args.stage_reset):
        parser.error('Other pinned apps currently support only the bounded startup probe (no input/stage reset).')
    if args.openbrush_root:
        if hashlib.sha256(args.apk.read_bytes()).hexdigest() != pin['sha256']:
            parser.error(f"APK must match the pinned {pin['asset']} release.")
        try:
            package = ET.parse(args.openbrush_root / 'AndroidManifest.xml').getroot().get('package')
        except ET.ParseError:
            parser.error('Decode the APK with prepare-openbrush.py --pin; Klepton needs text Android metadata.')
        if package != pin['package']:
            parser.error('Unexpected Android package; use the decoded pinned APK.')
    env = os.environ.copy()
    env.pop('QXR_STAGE_RESET_LIBRARY', None)
    env.pop('QXR_STAGE_RESET_JOURNAL', None)
    env.pop('QXR_RECENTER_LIBRARY', None)
    env.pop('QXR_RECENTER_JOURNAL', None)
    # Select one ICD for both the service and the client's Vulkan dispatch.
    env.pop('VK_ICD_FILENAMES', None)
    env.update(VK_DRIVER_FILES=str(args.icd.resolve()),
               XR_RUNTIME_JSON=str(build / 'openxr_monado-dev.json'),
               KL_VULKAN_LIBRARY=str(args.vulkan.resolve()), KL_VK_STRICT='1',
               KL_VK_ASYNC_PIPELINES='0', QXR_VULKAN_LIBRARY=str(args.vulkan.resolve()),
               QXR_OPENXR_LOADER=str(args.loader.resolve()), QXR_BINARIES=str(binaries),
               QXR_REMOTE_INPUT='1' if args.remote_input else '0', QXR_APP_INSPECT='0',
               QXR_APP_SECONDS='0',
               QXR_TRACE_SPACES='1' if args.trace_spaces or args.stage_reset else '0',
               P_OVERRIDE_ACTIVE_CONFIG='remote' if args.remote_input else 'simulated',
               QXR_RENDER_SEPARATE='1' if args.layout == 'separate' else '0',
               QXR_RUN_MODE='native' if args.native_control else 'android')
    if args.graphics == 'gles':
        env.update(QXR_GRAPHICS='gles', KL_GLFB='1', KL_GLFB_SIZE='64x64')
        if env.get('KL_GLFB_BACKEND') != 'zink':
            env['KL_ANGLE_DIR'] = str(args.angle.resolve())
    output.mkdir(parents=True)
    if args.stage_reset:
        env.update(QXR_STAGE_RESET_LIBRARY=str(control_library),
                   QXR_STAGE_RESET_JOURNAL=str(output / 'stage-reset.json'), QXR_APP_INSPECT='1')
    if args.recenter:
        with socket.socket() as probe:
            probe.bind(('127.0.0.1', 0))
            port = probe.getsockname()[1]
        env.update(P_OVERRIDE_ACTIVE_CONFIG='remote', REMOTE_PORT=str(port), REMOTE_W_PIXELS='1280',
                   REMOTE_H_PIXELS='720', QXR_TRACE_SPACES='1', QXR_TRACE_EVERY='15',
                   QXR_RECENTER_LIBRARY=str(control_library), QXR_RECENTER_JOURNAL=str(output / 'recenter.json'),
                   QXR_RECENTER_STAGE_ONLY='1' if args.stage_only_control else '0')
    if args.remote_devices and not args.remote_input:
        with socket.socket() as probe:
            probe.bind(('127.0.0.1', 0))
            port = probe.getsockname()[1]
        env.update(P_OVERRIDE_ACTIVE_CONFIG='remote', REMOTE_PORT=str(port), REMOTE_W_PIXELS='1280',
                   REMOTE_H_PIXELS='720')
    if args.remote_input:
        # Pick a loopback port; the service binds it before the client connects.
        with socket.socket() as probe:
            probe.bind(('127.0.0.1', 0))
            port = probe.getsockname()[1]
        env.update(P_OVERRIDE_ACTIVE_CONFIG='remote', REMOTE_PORT=str(port),
                   REMOTE_W_PIXELS='1280', REMOTE_H_PIXELS='720', QXR_REMOTE_INPUT='1',
                   QXR_REMOTE_JOURNAL=str(output / 'remote-input.jsonl'),
                   QXR_REMOTE_NEUTRAL='1' if args.neutral_input else '0')
    if args.openbrush_root:
        (output / 'userdata').mkdir()
        env.update(QXR_RUN_MODE='native-app' if native else 'unity-app' if generic else 'openbrush', QXR_APP_TARGET=target,
                   QXR_APP_SECONDS=str(args.app_seconds) if native else env['QXR_APP_SECONDS'],
                   QXR_PIN=str(args.pin.resolve()), QXR_APP_ROOT=str(args.openbrush_root.resolve()),
                   QXR_APK=str(args.apk.resolve()), QXR_USERDATA=str(output / 'userdata'), QXR_APP_FRAMES=str(args.app_frames))
        if args.remote_input:
            env['QXR_APP_INSPECT'] = '1'
    manifest = {'layout': args.layout, 'mode': env['QXR_RUN_MODE'], 'graphics': args.graphics,
                'headset': False, 'sha256': {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in required},
                'selection': {k: env[k] for k in ['XR_RUNTIME_JSON', 'VK_DRIVER_FILES', 'KL_VULKAN_LIBRARY', 'KL_VK_STRICT',
                                                  'KL_GLFB_BACKEND', 'KL_ZINK_DIR', 'KL_ANGLE_DIR'] if k in env}}
    manifest['gles_foveation'] = env.get('QXR_GLES_FOVEATION') == '1'
    manifest['gles_foveation_fixed'] = env.get('QXR_GLES_FOVEATION_FIXED') == '1'
    manifest['angular_foveation'] = env.get('QXR_FOVEATION') == 'angular'
    if manifest['angular_foveation']:
        env['KK_FDM_DEBUG'] = '1'
        env['MESA_LOG_LEVEL'] = 'info'
    manifest['simulated_gaze'] = args.simulated_gaze
    manifest['remote_input'] = args.remote_input
    manifest['stage_reset'] = args.stage_reset
    manifest['recenter'] = args.recenter
    manifest['stage_only_control'] = args.stage_only_control
    manifest['unity_allow_recentering'] = env.get('QXR_APP_ALLOW_RECENTERING', '0')
    manifest['neutral_input'] = args.neutral_input
    manifest['input_script'] = 'mndrmt3 five-phase acknowledgement' if args.remote_input and not args.openbrush_root else \
        'right-trigger and brush motion' if args.remote_input and not args.neutral_input else 'neutral'
    sources = sorted(p for folder in [HERE, HERE / 'tests']
                     for p in folder.iterdir() if p.is_file() and
                     (p.suffix in ('.c', '.h', '.m', '.py', '.json') or p.name == 'Makefile'))
    manifest['source_sha256'] = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in sources}
    if args.openbrush_root:
        manifest['app_frames'] = args.app_frames
        manifest['pin'] = pin
        if native:
            manifest['app_seconds'] = args.app_seconds
            stage = args.openbrush_root / 'sourcevr-stage.json'
            if stage.is_file():
                staged = json.loads(stage.read_text())
                manifest['game'] = staged.get('game')
                manifest['content_missing'] = staged.get('content_missing')
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    harness = ROOT / 'workspace/monado-claude-upstream-clean/scripts/macos/run-gpu-sync-service.py'
    command = [sys.executable, str(harness), '--build', str(build), '--output', str(output),
               '--client-timeout', str(max(90, args.app_seconds + 60)), '--sample-interval', '1',
               '--scale-percentage', str(args.scale),
               '--client', sys.executable, str(Path(__file__).resolve()), 'client']
    if args.simulated_gaze:
        command += ['--service-env', 'XRT_SIMULATED_EYE_GAZE=1']
    if args.simulated_gaze_loss:
        command += ['--service-env', 'XRT_SIMULATED_EYE_GAZE_LOSS=1']
    result = subprocess.run(command, env=env, check=False)
    if args.recenter:
        journal = output / 'recenter.json'
        verdict = json.loads(journal.read_text())['pass'] if journal.is_file() else False
        print(json.dumps({'recenter_pass': verdict, 'journal': str(journal)}), flush=True)
        return result.returncode or (0 if verdict else 1)
    if result.returncode:
        return result.returncode
    if args.remote_input and not args.openbrush_root:
        validation = check_input(output)
        (output / 'input-validation.json').write_text(json.dumps(validation, indent=2) + '\n')
        print(json.dumps(validation), flush=True)
        return 0
    if args.openbrush_root:
        validation = check_native_app(output) if native else check_unity_app(output) if generic else check_openbrush(output)
        (output / 'startup-validation.json').write_text(json.dumps(validation, indent=2) + '\n')
        print(json.dumps(validation), flush=True)
        return 0 if validation['pass'] else 1
    validation = check(output)
    (output / 'validation.json').write_text(json.dumps(validation, indent=2) + '\n')
    print(json.dumps(validation), flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
