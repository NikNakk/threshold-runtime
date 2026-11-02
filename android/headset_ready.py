# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
"""Require completed compositor startup, not merely the service socket."""
import time


def service_readiness(text):
    if 'Debug image target used' in text:
        if 'Could not find a display named' in text:
            return 'rejected', 'Tracking device detected, but the service could not find the PS VR2 macOS display and selected offscreen output.'
        return 'rejected', 'Service selected offscreen output instead of the headset display.'
    if 'Using builder simulated' in text or 'Using builder remote' in text:
        return 'rejected', 'Service selected simulated devices instead of PS VR2.'
    # The IPC socket is available before display selection and Vulkan renderer
    # initialization have finished. This marker is emitted after those steps.
    if 'Doing warm start' in text and 'Using builder psvr2' in text:
        return 'ready', 'PS VR2 device and compositor startup confirmed.'
    return 'waiting', 'Waiting for PS VR2 compositor startup.'


def wait_for_headset(log_path, timeout=20, clock=time.monotonic, sleep=time.sleep):
    deadline = clock() + timeout
    while True:
        try:
            text = log_path.read_text()
        except FileNotFoundError:
            text = ''
        state, reason = service_readiness(text)
        if state == 'ready':
            return reason
        if state == 'rejected':
            raise RuntimeError(reason + f' See {log_path}')
        if clock() >= deadline:
            raise RuntimeError(f'Headset compositor did not finish startup; see {log_path}')
        sleep(.05)
