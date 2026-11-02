#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
"""Offscreen user-recenter acceptance through Monado's remote head and libmonado.

The remote head turns and walks away twice. After each move, the probe does
what the PS VR2 Options hold does: recentre STAGE under the head (keeping the
floor) and, unless --stage-only, recenter the LOCAL spaces. The app's own
located views must then be back near its origin, facing forward, whichever
reference space it renders in.
"""
import ctypes
import json
import math
import re
import socket
import struct
import subprocess
import sys
import threading
import time
from remote_input import PACKET_SIZE, controller

STAGE = 3
MOVES = [(math.pi / 2, 1.0, -1.0), (-math.pi / 3, -0.8, 0.6)]  # yaw, x, z of the head in root


class Pose(ctypes.Structure):
    _fields_ = [('values', ctypes.c_float * 7)]  # quaternion xyzw, position xyz


def yaw_quat(yaw):
    return [0.0, math.sin(yaw / 2), 0.0, math.cos(yaw / 2)]


def head_packet(yaw, x, z):
    head = b'\0' * 96 + struct.pack('<7f?3x', *yaw_quat(yaw), x, 1.6, z, False)
    return b'mndrmt3\0' + head + controller(0, 0) + controller(1, 0)


def view_yaw(q):
    x, y, z, w = q
    return math.atan2(2 * (w * y + x * z), 1 - 2 * (y * y + x * x))


def run_recenter(command, port, library, journal, stage_only=False):
    lib = ctypes.CDLL(str(library))
    lib.mnd_root_create.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
    lib.mnd_root_destroy.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
    lib.mnd_root_destroy.restype = None
    lib.mnd_root_recenter_local_spaces.argtypes = [ctypes.c_void_p]
    for name in ('get', 'set'):
        getattr(lib, f'mnd_root_{name}_reference_space_offset').argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(Pose)]
    root = ctypes.c_void_p()
    deadline = time.monotonic() + 10
    while lib.mnd_root_create(ctypes.byref(root)) != 0:
        if time.monotonic() > deadline:
            raise RuntimeError('Cannot connect recenter probe to isolated Monado service')
        time.sleep(.2)
    # The remote builder's STAGE is its root and has no offset: record that
    # rather than fail, since the LOCAL recenter is still meaningful there.
    original = Pose()
    original.values[:] = [0, 0, 0, 1, 0, 0, 0]
    stage_offsettable = lib.mnd_root_get_reference_space_offset(root, STAGE, ctypes.byref(original)) == 0
    head = [0.0, 0.0, 0.0]
    stop = threading.Event()
    lock = threading.Lock()
    errors = []

    def sender():
        try:
            with socket.create_connection(('127.0.0.1', port), timeout=5) as sock:
                remaining = 2 * PACKET_SIZE
                while remaining:
                    data = sock.recv(remaining)
                    if not data:
                        raise RuntimeError('remote hub closed during bootstrap')
                    remaining -= len(data)
                while not stop.is_set():
                    with lock:
                        sock.sendall(head_packet(*head))
                    stop.wait(.005)
        except Exception as error:  # reported in the journal
            errors.append(repr(error))

    worker = threading.Thread(target=sender, daemon=True)
    worker.start()
    # Stage: 0 settle, then for each move: 'moved' (wait) -> 'recentred' (wait).
    events, samples = [], []
    state = {'phase': 'settle', 'move': 0, 'since': None, 'frame': 0}
    proc = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    timer = threading.Timer(85, proc.kill)  # inside the harness client timeout (90 s)
    timer.start()
    try:
        for line in proc.stdout:
            print(line, end='', flush=True)
            frame = re.search(r'quest-space: frame=(\d+) layer=0 ', line)
            if frame:
                state['frame'] = int(frame[1])
            view = re.search(r'quest-space: views=(\d+) space=(0x[0-9a-f]+) position=([-\d.,]+) orientation=([-\d.,]+)', line)
            if view:
                pos = [float(v) for v in view[3].split(',')]
                q = [float(v) for v in view[4].split(',')]
                samples.append({'phase': state['phase'], 'move': state['move'], 'space': view[2],
                                'x': pos[0], 'y': pos[1], 'z': pos[2], 'yaw_deg': math.degrees(view_yaw(q))})
            f = state['frame']
            if state['since'] is None:
                if f >= 200:
                    state['since'] = f
                continue
            if f - state['since'] < 150 or state['move'] >= len(MOVES) and state['phase'] == 'recentred':
                continue
            if state['phase'] in ('settle', 'recentred'):
                yaw, x, z = MOVES[state['move']]
                with lock:
                    head[:] = [yaw, x, z]
                state.update(phase='moved', since=f)
                events.append({'event': 'head-moved', 'frame': f, 'yaw_deg': math.degrees(yaw), 'x': x, 'z': z})
                print(f'quest-recenter: head moved yaw={math.degrees(yaw):.0f} x={x} z={z}', flush=True)
            else:
                yaw, x, z = MOVES[state['move']]
                # The Options hold: STAGE under the head, its yaw, floor height kept.
                offset = Pose()
                offset.values[:] = yaw_quat(yaw) + [x, original.values[5], z]
                stage_result = (lib.mnd_root_set_reference_space_offset(root, STAGE, ctypes.byref(offset))
                                if stage_offsettable else 'not offsettable')
                local_result = None if stage_only else lib.mnd_root_recenter_local_spaces(root)
                events.append({'event': 'recentred', 'frame': f, 'stage_result': stage_result,
                               'local_result': local_result})
                print(f'quest-recenter: recentred stage={stage_result} local={local_result}', flush=True)
                state.update(phase='recentred', since=f, move=state['move'] + 1)
        status = proc.wait()
    finally:
        timer.cancel()
        stop.set()
        worker.join(timeout=2)
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        if stage_offsettable:
            lib.mnd_root_set_reference_space_offset(root, STAGE, ctypes.byref(original))
        lib.mnd_root_destroy(ctypes.byref(root))

    def centred(s):
        return abs(s['x']) < .05 and abs(s['z']) < .05 and abs(s['yaw_deg']) < 3

    # The last sample after each recenter (and its move) decides; earlier ones
    # may predate the app handling the change event.
    per_move = []
    for move in range(len(MOVES)):
        moved = [s for s in samples if s['move'] == move and s['phase'] == 'moved']
        after = [s for s in samples if s['move'] == move + 1 and s['phase'] == 'recentred']
        per_move.append({'moved_last': moved[-1] if moved else None, 'recentred_last': after[-1] if after else None,
                         'moved_off_centre': bool(moved) and not centred(moved[-1]),
                         'recentred_centred': bool(after) and centred(after[-1])})
    recentred = sum(e['event'] == 'recentred' for e in events)
    valid = (status == 0 and not errors and recentred == len(MOVES) and
             all(m['moved_off_centre'] and m['recentred_centred'] for m in per_move))
    result = {'pass': valid, 'client_exit': status, 'stage_only_control': stage_only,
              'stage_offsettable': stage_offsettable, 'sender_errors': errors,
              'events': events, 'per_move': per_move, 'view_samples': samples, 'hardware': False}
    journal.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({k: result[k] for k in ('pass', 'client_exit', 'stage_only_control', 'per_move')}), flush=True)
    return status
