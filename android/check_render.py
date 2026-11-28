#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
"""Require guest progress AND Monado's exact stereo output/readback sequence."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re

RED, GREEN, BLUE = (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255)
PAIRS = [(RED, BLUE), (GREEN, RED), (BLUE, GREEN)]


def verify(manifest, summary, client, service):
    def require(condition, message):
        if not condition:
            raise ValueError(message)

    require(manifest['layout'] in ('array', 'separate'), 'unknown layout')
    require(manifest['mode'] in ('native', 'android'), 'unknown execution mode')
    require(manifest['headset'] is False and summary['simulated_hmd'] is True and
            summary['target'] == 'debug_image', 'not an offscreen simulated run')
    require(summary['client_exit'] == 0, 'client failed')
    require('quest-render: PASS' in client and 'quest-render: FAIL' not in client, 'render fixture did not pass')
    require('runtime=Monado' in client, 'not the Monado runtime')
    device = 'Remote HMD' if manifest.get('remote_input') else 'Simulated HMD'
    require(device in service and 'Debug image target used' in service, 'service target not verified')
    if manifest.get('graphics', 'vulkan') == 'gles':
        require(manifest['mode'] == 'android', 'GLES has no native control')
        require('gles-metal: session uses XR_KHR_metal_enable' in client, 'GLES session not on the Metal binding')
        require('gles-metal: release ordered by a Metal shared event' in client and 'no glFinish' in client,
                'expected GPU-ordered GLES handoff missing')
        expected = ('gles-metal: session uses XR_KHR_metal_enable', 'gles-metal: release ordered by a Metal shared event',
                    'gles-metal: array swapchain', 'gles-metal: copied swapchain',
                    'gles-metal: Zink direct swapchain:', 'gles-metal: Monado map view=',
                    'gles-metal: Monado eye state result=')
        adapter = [line for line in client.splitlines() if line.startswith('gles-metal: ')]
        require(all(line.startswith(expected) for line in adapter), 'GLES adapter reported a failure')
        require(manifest['layout'] == 'separate' or any(line.startswith(expected[2]) for line in adapter),
                'array GLES run did not use the layer-copy path')
        # Monado samples each eye's source texel 0 (top-left as composited) and
        # centre. The fixture paints its top rows white: a flip shows colour.
        sources = re.findall(r'vk-source frame=\d+ eye=(\d) image=\d+ rgba0=\(([^)]+)\) rgbaC=\(([^)]+)\)', service)
        lit = [(eye, top, centre) for eye, top, centre in sources if centre != '0,0,0,255']
        require(len(lit) >= 20, 'no source-image orientation samples')
        direct = 'gles-metal: Zink direct swapchain:' in client
        if manifest.get('angular_foveation'):
            require(direct and 'quest: angular foveation GLES' in client and
                    client.count('Direct angular maps: rendering and projection use the same image map') >= 2 and
                    'kk-monado: rate mapped pass' in client, 'direct angular maps were not rendered')
        if direct:
            # Direct Zink stores the GL image upside down; the compositor flips
            # it by XR_FB_composition_layer_image_layout. Raw source probes
            # therefore see the bottom colour at row zero.
            require(all(top == centre for _, top, centre in lit), 'direct GLES source has unexpected orientation')
        else:
            require(all(top == '255,255,255,255' for _, top, _ in lit), 'GLES image is vertically flipped in the runtime')
        if manifest.get('gles_foveation'):
            maps = re.findall(r'Monado map view=(\d+) revision=\d+ enabled=1 logical=(\d+)x(\d+) physical=(\d+)x(\d+)', client)
            require(direct and {m[0] for m in maps} == {'0', '1'}, 'missing per-eye Monado rate maps')
            require(all(int(pw) * int(ph) < int(w) * int(h) for _, w, h, pw, ph in maps),
                    'Monado maps did not reduce the physical render extent')
            require('kk-monado: rate mapped pass' in client, 'KosmicKrisp did not apply the Monado map')
            if manifest.get('simulated_gaze') and not manifest.get('gles_foveation_fixed'):
                gaze = re.findall(r'Monado eye state result=0 valid=1 centres=([-\d.]+),([-\d.]+)', client)
                require(len(gaze) >= 20, 'missing valid simulated gaze evidence')
                xs, ys = zip(*((float(x), float(y)) for x, y in gaze))
                require(max(xs) - min(xs) > .05 or max(ys) - min(ys) > .05, 'simulated gaze did not move')
                revisions = re.findall(r'Monado map view=\d revision=(\d+)', client)
                require(len(set(revisions)) >= 3, 'gaze did not change Monado rate maps')
    else:
        require('no queue-idle wait' in client, 'expected native GPU-ordered handoff missing')
    frames = re.findall(r'quest-render: frame=(\d+) phase=(\d+) time=(\d+) period=(\d+) image0=(\d+) image1=(\d+)', client)
    require(len(frames) == 80, 'need all 80 rendered frames')
    frames = [tuple(map(int, row)) for row in frames]
    require([row[0] for row in frames] == list(range(80)), 'missing/duplicate/reordered guest frames')
    require(all(row[1] == row[0] // 20 and row[3] > 0 for row in frames), 'bad phase or display period')
    require(all(a[2] < b[2] for a, b in zip(frames, frames[1:])), 'non-increasing display times')
    expected_chains = 2 if manifest['layout'] == 'separate' else 1
    chains = re.findall(r'quest-render: chain=(\d+) images=(\d+) layers=(\d+)', client)
    require(len(chains) == expected_chains, 'wrong swapchain count')
    reuse = re.findall(r'quest-render: reuse chain=(\d+) used=(\d+) repeated=(\d+)', client)
    require(len(reuse) == expected_chains, 'missing reuse evidence')
    require({int(row[0]) for row in chains} == set(range(expected_chains)) and
            {int(row[0]) for row in reuse} == set(range(expected_chains)), 'duplicate/missing chain identifiers')
    for c, images, layers in chains:
        c, images, layers = int(c), int(images), int(layers)
        require(c < expected_chains and 2 <= images <= 8, 'wrong chain/image count')
        require(layers == (1 if expected_chains == 2 else 2), 'wrong array size')
        counts = Counter(row[4 + c] for row in frames)
        require(all(index < images for index in counts), 'image index out of range')
        require(len(counts) >= 2 and sum(n > 1 for n in counts.values()) >= 2, 'images not recycled')
    for c, used, repeated in reuse:
        counts = Counter(row[4 + int(c)] for row in frames)
        require(int(used) == len(counts) and int(repeated) == sum(n > 1 for n in counts.values()), 'incorrect reuse report')

    # Check the composed left/right interiors; the center is the distorted
    # inter-eye seam and deliberately excluded. Invalid pairs never get skipped.
    samples = re.findall(r'vk-target frame=(\d+).*rgbaL=\(([^)]+)\).*rgbaR=\(([^)]+)\)', service)
    require(samples, 'no compositor GPU pixel evidence')
    sequence, counts, frame_ids = [], [], []
    for frame, left, right in samples:
        pair = tuple(tuple(map(int, s.split(','))) for s in (left, right))
        require(pair in PAIRS, f'wrong stereo pixels in compositor frame {frame}: {pair}')
        phase = PAIRS.index(pair)
        if not sequence or sequence[-1] != phase:
            sequence.append(phase)
            counts.append(0)
        counts[-1] += 1
        frame_ids.append(int(frame))
    require(all(a < b for a, b in zip(frame_ids, frame_ids[1:])), 'compositor sample IDs not increasing')
    require(sequence == [0, 1, 2, 0], f'wrong compositor color/reuse sequence: {sequence}')
    require(all(n >= 2 for n in counts), 'need repeated GPU samples in each phase')
    return {'mode': manifest['mode'], 'layout': manifest['layout'], 'graphics': manifest.get('graphics', 'vulkan'),
            'rendered_frames': 80,
            'compositor_samples': len(samples), 'phase_samples': counts, 'pixel_sequence': sequence,
            'swapchain_images': [int(row[1]) for row in chains], 'pass': True}


def check(path):
    return verify(json.loads((path / 'manifest.json').read_text()),
                  json.loads((path / 'summary.json').read_text()),
                  (path / 'client.txt').read_text(), (path / 'service.log').read_text())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    args = parser.parse_args()
    result = check(args.run)
    (args.run / 'validation.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()
