# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
"""Offscreen-only stage-offset injection through Monado's public control API."""
import ctypes
import json
import re
import subprocess
import threading


class Pose(ctypes.Structure):
    _fields_ = [('values', ctypes.c_float * 7)]


def run_stage_reset(command, library, journal):
    lib = ctypes.CDLL(str(library))
    lib.mnd_root_create.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
    lib.mnd_root_destroy.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
    lib.mnd_root_destroy.restype = None
    for name in ('get', 'set'):
        getattr(lib, f'mnd_root_{name}_reference_space_offset').argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(Pose)]
    root = ctypes.c_void_p()
    if lib.mnd_root_create(ctypes.byref(root)) != 0:
        raise RuntimeError('Cannot connect stage probe to isolated Monado service')
    original, offset = Pose(), Pose()
    changed = event_seen = False
    stage = None
    submitted_after = []
    timeout = threading.Event()
    proc = None
    watchdog = None
    try:
        proc = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        def expire():
            timeout.set()
            proc.kill()
        watchdog = threading.Timer(35, expire)
        watchdog.start()
        for line in proc.stdout:
            print(line, end='', flush=True)
            created = re.search(r'quest-space: create .*type=3 space=(0x[0-9a-f]+) result=0', line)
            if created:
                stage = created[1]
            if changed and 'quest-space: change ' in line and 'type=3 ' in line:
                event_seen = True
            submitted = re.search(r'quest-space: frame=(\d+) layer=0 .*space=(0x[0-9a-f]+)', line)
            if submitted and changed:
                submitted_after.append(submitted[2])
            if submitted and int(submitted[1]) >= 300 and not changed:
                if lib.mnd_root_get_reference_space_offset(root, 3, ctypes.byref(original)) != 0:
                    raise RuntimeError('Cannot read original stage offset')
                ctypes.memmove(ctypes.byref(offset), ctypes.byref(original), ctypes.sizeof(Pose))
                # A clear one-metre shift and 90-degree yaw, preserving floor height.
                offset.values[0:4] = [0, .70710678, 0, .70710678]
                offset.values[4] += 1
                if lib.mnd_root_set_reference_space_offset(root, 3, ctypes.byref(offset)) != 0:
                    raise RuntimeError('Cannot inject stage offset')
                changed = True
                print('quest-stage-control: injected one-metre shift and 90-degree yaw', flush=True)
        status = proc.wait()
        valid = (status == 0 and not timeout.is_set() and changed and event_seen and stage
                 and submitted_after and all(space == stage for space in submitted_after))
        result = {'pass': bool(valid), 'client_exit': status, 'timed_out': timeout.is_set(),
                  'stage_changed': changed, 'stage_event_received': event_seen,
                  'initial_stage': stage, 'submitted_spaces_after_change': submitted_after,
                  'original_offset': list(original.values), 'injected_offset': list(offset.values),
                  'hardware': False}
        journal.write_text(json.dumps(result, indent=2) + '\n')
        if not valid:
            raise RuntimeError('Stage-reset acceptance failed; inspect stage-reset.json and client.txt')
        return status
    finally:
        if watchdog:
            watchdog.cancel()
        if proc and proc.poll() is None:
            proc.kill()
            proc.wait()
        if changed:
            lib.mnd_root_set_reference_space_offset(root, 3, ctypes.byref(original))
        lib.mnd_root_destroy(ctypes.byref(root))
