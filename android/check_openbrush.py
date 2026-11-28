#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Validate bounded app startup separately from the fixture's exact pixel test."""
import argparse
import json
from pathlib import Path
import re


def gles_foveation_stages(manifest, client):
    if not manifest.get('gles_foveation'):
        return []
    maps = re.findall(r'Monado map view=(\d+) revision=(\d+) enabled=1 logical=(\d+)x(\d+) physical=(\d+)x(\d+)', client)
    stages = [('Monado rate maps applied to both eyes',
               {m[0] for m in maps} == {'0', '1'} and
               all(int(pw) * int(ph) < int(w) * int(h) for _, _, w, h, pw, ph in maps) and
               'kk-monado: rate mapped pass' in client and
               'kk-monado: unsupported' not in client)]
    if manifest.get('simulated_gaze') and not manifest.get('gles_foveation_fixed'):
        gaze = re.findall(r'Monado eye state result=0 valid=1 centres=([-\d.]+),([-\d.]+)', client)
        xs = [float(x) for x, _ in gaze]
        ys = [float(y) for _, y in gaze]
        stages.append(('moving runtime-owned gaze', len(gaze) >= 20 and
                       (max(xs) - min(xs) > .05 or max(ys) - min(ys) > .05) and
                       len({m[1] for m in maps}) >= 3))
    return stages


def angular_foveation_stages(manifest, client):
    if not manifest.get('angular_foveation'):
        return []
    if manifest['graphics'] == 'gles':
        active = ('quest: angular foveation GLES' in client and
                  client.count('Direct angular maps: rendering and projection use the same image map') >= 2 and
                  'kk-monado: rate mapped pass' in client)
    else:
        active = ('quest: angular foveation Vulkan' in client and
                  "profiles from the OpenXR runtime's process profile (2 views)" in client and
                  re.search(r'kk-fdm: pass density .* views 0x[0-9a-f]+ mapped', client) is not None)
    return [('angular profile rendered with rate maps', active)]


def check_unity_app(path):
    """Startup evidence for another pinned Unity OpenXR app: no app-specific state."""
    manifest = json.loads((path / 'manifest.json').read_text())
    pin = manifest['pin']
    summary = json.loads((path / 'summary.json').read_text())
    client, service = (path / 'client.txt').read_text(), (path / 'service.log').read_text()
    stages = [
        ('offscreen probe completed', manifest['mode'] == 'unity-app' and manifest['headset'] is False and
         summary['client_exit'] == 0 and summary['simulated_hmd'] is True and summary['target'] == 'debug_image'),
        ('pinned APK', pin['sha256'] in manifest['sha256'].values()),
        ('Android metadata', 'guest package ' + pin['package'] in client and
         f"guest version {pin['version_code']} / {pin['release']}" in client),
        (('Monado GLES session on Metal' if manifest.get('graphics') == 'gles' else 'Monado Vulkan session'),
         ('gles-metal: session uses XR_KHR_metal_enable' in client and
          'gles-metal: release ordered by a Metal shared event' in client)
         if manifest.get('graphics') == 'gles' else
         ('Runtime Name: Monado' in client and 'LOG in xrCreateVulkanDeviceKHR' in client and
          'Vulkan client frame handoff' in client)),
        ('session focused', 'XR_SESSION_STATE_VISIBLE->XR_SESSION_STATE_FOCUSED' in client),
        ('all callbacks', f"Unity frame callback={manifest['app_frames'] - 1} result=1" in client),
        ('offscreen service', 'Debug image target used' in service and 'Simulated HMD' in service),
    ]
    stages.extend(gles_foveation_stages(manifest, client))
    stages.extend(angular_foveation_stages(manifest, client))
    samples = re.findall(r'vk-target frame=(\d+).*rgbaL=\(([^)]+)\).*rgbaR=\(([^)]+)\)', service)
    pairs = [tuple(tuple(map(int, color.split(','))) for color in (l, r)) for _, l, r in samples]
    nonblack = [pair for pair in pairs if any(pair[0][:3]) and any(pair[1][:3])]
    stages.append(('changing nonblack stereo output', len(nonblack) >= 20 and len(set(nonblack)) >= 2))
    failed = [name for name, ok in stages if not ok]
    return {'pass': not failed, 'app': pin.get('app', pin['package']), 'release': pin['release'],
            'package': pin['package'], 'passed': [name for name, ok in stages if ok], 'failed': failed,
            'unity_callbacks_requested': manifest['app_frames'], 'compositor_samples': len(samples),
            'nonblack_stereo_samples': len(nonblack), 'distinct_nonblack_pairs': len(set(nonblack)),
            'headset_validated': False, 'input_validated': False, 'pixel_correctness_validated': False}


def check_native_app(path):
    """Staged startup evidence for a pinned NativeActivity GLES app (SourceVR)."""
    manifest = json.loads((path / 'manifest.json').read_text())
    pin = manifest['pin']
    summary = json.loads((path / 'summary.json').read_text())
    client, service = (path / 'client.txt').read_text(), (path / 'service.log').read_text()
    releases = client.count('gles-metal: release ordered by a Metal shared event')
    stages = [
        ('offscreen probe completed', manifest['mode'] == 'native-app' and manifest['headset'] is False and
         summary['client_exit'] == 0 and summary['simulated_hmd'] is True and summary['target'] == 'debug_image'),
        ('pinned APK', pin['sha256'] in manifest['sha256'].values()),
        ('engine graph mapped', 'mapped liblauncher.so' in client),
        ('ANativeActivity_onCreate', 'onCreate returned;' in client),
        ('Monado GLES session on Metal', 'gles-metal: session uses XR_KHR_metal_enable' in client),
        ('GPU-ordered frame handoff', releases >= 1),
        ('probe ran to its deadline', 'quest-app: pumped looper' in client),
        ('offscreen service', 'Debug image target used' in service and
         ('Simulated HMD' in service or 'Remote HMD' in service)),
    ]
    stages.extend(gles_foveation_stages(manifest, client))
    stages.extend(angular_foveation_stages(manifest, client))
    samples = re.findall(r'vk-target frame=(\d+).*rgbaL=\(([^)]+)\).*rgbaR=\(([^)]+)\)', service)
    pairs = [tuple(tuple(map(int, color.split(','))) for color in (l, r)) for _, l, r in samples]
    nonblack = [pair for pair in pairs if any(pair[0][:3]) and any(pair[1][:3])]
    stages.append(('changing nonblack stereo output', len(nonblack) >= 20 and len(set(nonblack)) >= 2))
    failed = [name for name, ok in stages if not ok]
    return {'pass': not failed, 'app': pin['app'], 'release': pin['release'], 'game': manifest.get('game'),
            'passed': [name for name, ok in stages if ok], 'failed': failed,
            'compositor_samples': len(samples), 'nonblack_stereo_samples': len(nonblack),
            'distinct_nonblack_pairs': len(set(nonblack)), 'headset_validated': False,
            'input_validated': False, 'pixel_correctness_validated': False}


def check_openbrush(path):
    pin = json.loads(Path(__file__).with_name('openbrush-mvp.json').read_text())
    manifest = json.loads((path / 'manifest.json').read_text())
    summary = json.loads((path / 'summary.json').read_text())
    client, service = (path / 'client.txt').read_text(), (path / 'service.log').read_text()

    def require(condition, message):
        if not condition:
            raise ValueError(message)

    require(manifest['mode'] == 'openbrush' and manifest['headset'] is False and
            summary['client_exit'] == 0 and summary['simulated_hmd'] is True and
            summary['target'] == 'debug_image', 'app probe did not complete offscreen')
    require(pin['sha256'] in manifest['sha256'].values(), 'unpinned APK')
    require('guest package ' + pin['package'] in client and
            f"guest version {pin['version_code']} / {pin['release']}" in client, 'wrong Android metadata')
    require('Runtime Name: Monado' in client and 'LOG in xrCreateVulkanDeviceKHR' in client and
            'Vulkan client frame handoff' in client,
            'native Monado Vulkan session not established')
    require('XR_SESSION_STATE_VISIBLE->XR_SESSION_STATE_FOCUSED' in client, 'session did not focus')
    require('App State <- FirstRunIntro' in client, 'did not reach first-run introduction')
    require(f"Unity frame callback={manifest['app_frames'] - 1} result=1" in client,
            'did not complete all requested callbacks')
    remote = manifest.get('remote_input', False)
    require('Debug image target used' in service and ('Remote HMD' if remote else 'Simulated HMD') in service,
            'wrong service target')
    samples = re.findall(r'vk-target frame=(\d+).*rgbaL=\(([^)]+)\).*rgbaR=\(([^)]+)\)', service)
    pairs = [tuple(tuple(map(int, color.split(','))) for color in (l, r)) for _, l, r in samples]
    nonblack = [pair for pair in pairs if any(pair[0][:3]) and any(pair[1][:3])]
    require(len(nonblack) >= 20 and len(set(nonblack)) >= 2, 'no changing nonblack stereo GPU output')
    result = {'pass': True, 'release': pin['release'], 'package': pin['package'],
            'unity_callbacks': manifest['app_frames'], 'observed_state': 'FirstRunIntro',
            'compositor_samples': len(samples), 'nonblack_stereo_samples': len(nonblack),
            'distinct_nonblack_pairs': len(set(nonblack)), 'headset_validated': False,
            'input_validated': False, 'pixel_correctness_validated': False,
            'note': 'GPU samples may repeat app images; callback/sample counts are not unique rendered-frame counts.'}
    if remote:
        states = re.findall(r'quest-app-state: callback=(\d+) strokes=(-?\d+) tutorial=(-?\d+) state=(-?\d+) valid=(\d+)', client)
        states = [tuple(map(int, row[:4])) for row in states if row[4] == '111']
        require(len(states) >= 5, 'missing read-only app-state evidence')
        require('App State <- Standard' in client, 'did not reach the standard application state')
        journal = [json.loads(line) for line in (path / 'remote-input.jsonl').read_text().splitlines()]
        require(journal and journal[-1]['event'] == 'finish', 'remote input sender did not finish')
        pressed = sum(row.get('right_trigger_pressed', False) for row in journal)
        counts = [row[1] for row in states]
        neutral = manifest.get('neutral_input', False)
        if neutral:
            require(pressed == 0 and max(counts) == 0, 'neutral control received presses or created strokes')
        else:
            require(pressed >= 2 and min(counts) == 0 and counts[-1] >= 2 and
                    len(set(counts)) >= 3, 'scripted controller actions did not create increasing strokes')
        result.update(observed_state='Standard', strokes_final=counts[-1], strokes_max=max(counts),
                      valid_app_snapshots=len(states), neutral_input=neutral,
                      input_validated=not neutral, input_backend='Monado remote Index with Touch binding emulation',
                      physical_controllers_validated=False, haptics_validated=False)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    args = parser.parse_args()
    mode = json.loads((args.run / 'manifest.json').read_text())['mode']
    result = check_unity_app(args.run) if mode == 'unity-app' else \
        check_native_app(args.run) if mode == 'native-app' else check_openbrush(args.run)
    (args.run / 'startup-validation.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()
