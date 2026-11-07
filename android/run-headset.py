#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""User-run PS VR2/Sense smoke test. --dry-run never starts a service or device."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from headset_ready import wait_for_headset

HERE = Path(__file__).resolve().parent
# Builds, app trees, APKs and runs live in the workspace (THRESHOLD_WORKSPACE).
ROOT = Path(os.environ.get('THRESHOLD_WORKSPACE', Path.home() / 'Code/alyx-native')).expanduser().resolve()


def client():
    output = Path(os.environ['QXR_HEADSET_OUTPUT'])
    service_log = output.with_name(output.name + '-monado') / 'service.log'
    output.mkdir()
    try:
        print(wait_for_headset(service_log), flush=True)
    except RuntimeError as error:
        (output / 'manifest.json').write_text(json.dumps({'headset': True, 'client_started': False,
            'client_exit': 1, 'stop_reason': 'headset_not_ready', 'error': str(error)}, indent=2) + '\n')
        print(f'Refusing headset pilot: {error}', file=sys.stderr)
        return 1
    userdata = output / 'userdata'
    userdata.mkdir()
    env = os.environ.copy()
    duration = int(env['QXR_HEADSET_SECONDS'])
    # Frames unlimited: the duration (or Ctrl-C when it is 0) ends the run.
    env.update(QXR_APP_FRAMES='0', QXR_APP_SECONDS=str(duration), QXR_APP_INSPECT='0', QXR_REMOTE_INPUT='0')
    target = env['QXR_HEADSET_TARGET']
    native = env.get('QXR_HEADSET_NATIVE') == '1'
    app = ['--native-app', target] if native else ['--openbrush'] if target == 'openbrush' else ['--unity-app', target]
    command = [str(ROOT / 'build/quest-mvp/quest_host'), '--loader', '/usr/local/lib/libopenxr_loader.dylib',
               *app, env['QXR_HEADSET_APP_ROOT'], '--apk', env['QXR_HEADSET_APK'],
               '--userdata', str(userdata)]
    manifest = {'headset': True, 'app_target': target, 'manual_validation_required': True,
                'scripted_input': False, 'frame_callback_limit': None,
                'duration_seconds': duration or None, 'client_timeout_seconds': duration + 30 if duration else None, 'command': command,
                'environment': {k: env[k] for k in ('XR_RUNTIME_JSON', 'VK_DRIVER_FILES', 'KL_VULKAN_LIBRARY',
                    'KL_GLFB', 'KL_ANGLE_DIR', 'KL_GLFB_SIZE',
                    'SIMULATED_ENABLE', 'SIMULATED_DESKTOP', 'QWERTY_ENABLE', 'PSVR2_CAMERA_STREAMS',
                    'PSVR2_SENSE_6DOF', 'PSVR2_SENSE_6DOF_CALIBRATION', 'XRT_COMPOSITOR_SCALE_PERCENTAGE') if k in env}}
    manifest['host_sha256'] = hashlib.sha256(Path(command[0]).read_bytes()).hexdigest()
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(f'{target} headset logs:', output / 'client.log', flush=True)
    reason = 'process_exit'
    with (output / 'client.log').open('w') as log:
        child = subprocess.Popen(command, env=env, stdout=log, stderr=log)
        try:
            code = child.wait(timeout=duration + 30 if duration else None)
        except subprocess.TimeoutExpired:
            reason = 'timeout'
            child.terminate()
            try:
                child.wait(timeout=5)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
            code = 124
        except KeyboardInterrupt:
            reason = 'user_interrupt'
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
            code = 130
    manifest.update(client_exit=code, stop_reason=reason, visual_validation='pending', physical_input_validation='pending')
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print('Pilot stopped:', reason, '; visual/input acceptance remains manual.', flush=True)
    return code if code >= 0 else 128 - code


def main():
    if sys.argv[1:] == ['client']:
        return client()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dry-run', action='store_true')
    parser.add_argument('--output', type=Path, default=ROOT / 'runs' / time.strftime('quest-headset-%Y%m%dT%H%M%SZ', time.gmtime()))
    parser.add_argument('--scale', type=int, default=50, help='Initial render-scale percentage (20–100)')
    parser.add_argument('--duration', type=int, default=180, help='Interactive run duration in seconds (30–7200; 0 = no limit, stop with Ctrl-C)')
    parser.add_argument('--pin', type=Path, default=Path(__file__).with_name('openbrush-mvp.json'),
                        help='Pinned app release (default: Open Brush)')
    parser.add_argument('--app-root', type=Path, help='Decoded app tree (default derived from the pin)')
    parser.add_argument('--apk', type=Path, help='Override the APK path (default: workspace/quest-apks/<pin asset>)')
    parser.add_argument('--angle', type=Path, default=Path.home() / 'Code/chromium/src/out/angle-quest-host',
                        help='ANGLE libEGL/libGLESv2 directory for native GLES pins')
    args = parser.parse_args()
    if not 20 <= args.scale <= 100:
        parser.error('--scale must be between 20 and 100')
    if args.duration != 0 and not 30 <= args.duration <= 7200:
        parser.error('--duration must be 0 (no limit) or between 30 and 7200 seconds')
    output = args.output.resolve()
    companions = [output, output.with_name(output.name + '-monado'), output.with_name(output.name + '-timing')]
    if any(p.exists() for p in companions):
        parser.error('Use a new output name, including its -monado and -timing companions.')
    build = ROOT / 'build/monado-upstream-clean-headset'
    pin = json.loads(args.pin.read_text())
    target = pin.get('target', 'openbrush')
    default_tree = 'openbrush-mvp' if target == 'openbrush' else f"{target}-{pin['release']}"
    app = (args.app_root or ROOT / 'workspace/quest-apps' / default_tree).resolve()
    apk = (args.apk or ROOT / 'workspace/quest-apks' / pin['asset']).expanduser().resolve()
    agent = Path.home() / 'Library/LaunchAgents/org.freedesktop.monado.service.plist'
    native = pin.get('kind') == 'native'
    entry = [app / 'lib/arm64-v8a/liblauncher.so', app / 'quest-env', args.angle.resolve() / 'libEGL.dylib',
             args.angle.resolve() / 'libGLESv2.dylib'] if native else [app / 'lib/arm64-v8a/libmain.so']
    required = [ROOT / 'build/quest-mvp/quest_host', app / 'AndroidManifest.xml', app / 'apktool.yml',
                *entry, apk, agent, build / 'openxr_monado-dev.json',
                build / 'src/xrt/targets/service/monado-service', Path('/usr/local/lib/libopenxr_loader.dylib'),
                Path('/opt/homebrew/lib/libvulkan.1.dylib')]
    for path in required:
        if not path.is_file():
            parser.error(f'Missing prerequisite: {path}')
    if hashlib.sha256(apk.read_bytes()).hexdigest() != pin['sha256']:
        parser.error('APK does not match the pin.')
    if ET.parse(app / 'AndroidManifest.xml').getroot().get('package') != pin['package']:
        parser.error('Decoded app metadata has the wrong package.')
    installed = plistlib.loads(agent.read_bytes()).get('EnvironmentVariables', {})
    calibration = Path(installed.get('PSVR2_SENSE_6DOF_CALIBRATION', ''))
    if installed.get('PSVR2_SENSE_6DOF') != '1' or installed.get('PSVR2_CAMERA_STREAMS') != '1' or not calibration.is_file():
        parser.error('The existing headset service must have working Sense optical tracking/calibration configured.')
    runtime = json.loads((build / 'openxr_monado-dev.json').read_text())['runtime']['library_path']
    if not Path(runtime).is_file():
        parser.error('Headset runtime library is missing.')
    plan = {'headset': 'PS VR2', 'app': pin.get('app', pin['package']), 'release': pin['release'],
            'graphics': 'GLES on ANGLE via XR_KHR_metal_enable' if native else 'Vulkan',
            'target': target, 'app_root': str(app), 'apk': str(apk),
            'unity_recentering_override': target == 'openbrush', 'controllers': 'physical Sense; existing optical calibration',
            'build': str(build), 'runtime': runtime, 'output': str(output),
            'render_scale_percentage': args.scale, 'scripted_input': False,
            'max_callbacks': None, 'duration_seconds': args.duration or None, 'timeout_seconds': args.duration + 30 if args.duration else None,
            'hardware_started': False, 'installed_service_changed': False}
    print(json.dumps(plan, indent=2), flush=True)
    if args.dry_run:
        print('Dry run: files, APK identity and calibration checked; device availability is not tested.')
        return 0
    env = os.environ.copy()
    for key in ['P_OVERRIDE_ACTIVE_CONFIG', 'REMOTE_PORT', 'REMOTE_W_PIXELS', 'REMOTE_H_PIXELS',
                'MONADO_SERVICE_ENV', 'PSVR2_CAMERA_STREAMS', 'PSVR2_SENSE_6DOF', 'PSVR2_SENSE_6DOF_CALIBRATION',
                'VK_ICD_FILENAMES']:
        env.pop(key, None)
    # Matching-service wrapper imports the configured hardware values from the
    # existing LaunchAgent. Explicit test overrides stay confined to this run.
    env.update(QXR_HEADSET_TARGET=target, QXR_HEADSET_APP_ROOT=str(app), QXR_HEADSET_APK=str(apk.resolve()),
               QXR_HEADSET_OUTPUT=str(output), QXR_HEADSET_SECONDS=str(args.duration), KL_VULKAN_LIBRARY='/opt/homebrew/lib/libvulkan.1.dylib',
               KL_VK_STRICT='1', KL_VK_ASYNC_PIPELINES='0', QXR_REMOTE_INPUT='0', QXR_APP_INSPECT='0',
               XRT_MACOS_CLIENT_COMPOSITOR='0', XRT_COMPOSITOR_SCALE_PERCENTAGE=str(args.scale),
               PSVR2_TIMING_TRACE_DIR=str(companions[2]), XRT_LOG='info')
    if native:
        env.update(QXR_HEADSET_NATIVE='1', KL_GLFB='1', KL_ANGLE_DIR=str(args.angle.resolve()), KL_GLFB_SIZE='64x64')
    companions[2].mkdir(parents=True)
    command = [sys.executable, str(ROOT / 'kk-tests/with-matching-monado-headset.py'),
               '--mode', 'headset', '--build', str(build), '--output', str(output),
               '--', sys.executable, str(Path(__file__).resolve()), 'client']
    return subprocess.run(command, env=env, check=False).returncode


if __name__ == '__main__':
    raise SystemExit(main())
