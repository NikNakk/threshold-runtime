#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
"""Drive Monado's existing loopback-only mndrmt3 test-device protocol."""
import json
import math
import re
import socket
import struct
import threading
import time

PACKET_SIZE = 376


def clock():
    # Shared CLOCK_MONOTONIC epoch, including on Apple's Python 3.9.
    return time.clock_gettime(time.CLOCK_MONOTONIC)


def controller(hand, phase, app_trigger=False, brush_dx=0):
    x = (.4 if phase == 4 else .35 if phase == 3 else .25) * (1 if hand else -1)
    trigger = [(0, 0), (.25, .75), (.75, .25), (0, 0), (.1, .4)][phase][hand]
    squeeze = [(0, 0), (.2, .6), (.6, .2), (0, 0), (.3, .7)][phase][hand]
    stick = [((0, 0), (0, 0)), ((-.5, .25), (.5, -.25)), ((.5, -.25), (-.5, .25)),
             ((0, 0), (0, 0)), ((0, 0), (0, 0))][phase][hand]
    active = not (phase == 3 and hand == 1)
    button = (phase == 1 and hand == 0) or (phase == 2 and hand == 1)
    if app_trigger:
        trigger = 1.0 if hand else 0.0
    if hand:
        x += brush_dx
    pose = struct.pack('<7f', 0, 0, 0, 1, x, 1.2, -.4)
    motion = struct.pack('<6f', 0, 0, 0, 0, 0, 0)
    curl = struct.pack('<5f', 0, trigger, squeeze, squeeze, squeeze)
    controls = struct.pack('<3f2ff2f', trigger, squeeze, squeeze, *stick, 0, 0, 0)
    flags = struct.pack('<16?', False, active, False, False, button, button, False, False,
                        trigger > .95, trigger > 0, False, False, False, False, False, False)
    data = pose + motion + curl + controls + flags
    assert len(data) == 120
    return data


def packet(phase, app_trigger=False, brush_dx=0):
    head = b'\0' * 96 + struct.pack('<7f?3x', 0, 0, 0, 1, 0, 1.6, 0, False)
    data = b'mndrmt3\0' + head + controller(0, phase, app_trigger, brush_dx) + controller(1, phase, app_trigger, brush_dx)
    assert len(data) == PACKET_SIZE
    return data


class RemoteInput:
    def __init__(self, port, journal, app=False, neutral=False):
        self.port, self.journal, self.app, self.neutral = port, journal, app, neutral
        self.phase = 0
        self.observed = []
        self.intro_at = None
        self.stop = threading.Event()
        self.lock = threading.Lock()
        self.error = None
        self.packets = 0

    def on_line(self, line):
        with self.lock:
            if self.app and 'App State <- FirstRunIntro' in line and self.intro_at is None:
                self.intro_at = clock()
            match = re.search(r'quest-input: observed phase=(\d+)', line)
            if match:
                phase = int(match[1])
                if phase == self.phase and phase not in self.observed:
                    self.observed.append(phase)
                    self.phase = min(4, phase + 1)

    def run(self):
        try:
            with socket.create_connection(('127.0.0.1', self.port), timeout=5) as sock:
                # Remote hub emits reset and latest state before reading packets.
                remaining = 2 * PACKET_SIZE
                while remaining:
                    data = sock.recv(remaining)
                    if not data:
                        raise RuntimeError('remote hub closed during bootstrap')
                    remaining -= len(data)
                sock.settimeout(1)
                previous = None
                with self.journal.open('w') as log:
                    while not self.stop.is_set():
                        with self.lock:
                            phase, intro = self.phase, self.intro_at
                        pressed = self.app and not self.neutral and intro is not None and int((clock() - intro) / .5) % 2 == 1
                        state = (phase, pressed)
                        elapsed = clock() - intro if intro is not None else 0
                        brush_dx = .15 * math.sin(elapsed * 4 * math.pi) if self.app and not self.neutral else 0
                        sock.sendall(packet(0 if self.app else phase, pressed, brush_dx))
                        self.packets += 1
                        if state != previous:
                            log.write(json.dumps({'event': 'send-state', 'phase': phase, 'right_trigger_pressed': pressed,
                                                  'packets': self.packets, 'time': clock(), 'clock': 'CLOCK_MONOTONIC'}) + '\n')
                            log.flush()
                            previous = state
                        self.stop.wait(.005)
                    sock.sendall(packet(0))
                    log.write(json.dumps({'event': 'finish', 'packets': self.packets, 'observed': self.observed}) + '\n')
        except Exception as error:
            self.error = error


def run_client(command, port, journal, app=False, neutral=False):
    """Keep packet injection alive while forwarding both client output streams."""
    import subprocess
    import sys
    sender = RemoteInput(port, journal, app, neutral)
    worker = threading.Thread(target=sender.run, daemon=True)
    worker.start()
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)

    def relay(stream, target):
        for line in stream:
            sender.on_line(line)
            print(line, end='', file=target, flush=True)

    readers = [threading.Thread(target=relay, args=(process.stdout, sys.stdout), daemon=True),
               threading.Thread(target=relay, args=(process.stderr, sys.stderr), daemon=True)]
    for reader in readers:
        reader.start()
    try:
        try:
            result = process.wait(timeout=55)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            result = 124
        for reader in readers:
            reader.join(timeout=2)
    finally:
        sender.stop.set()
        worker.join(timeout=2)
    if sender.error:
        print(f'quest-input: sender failed: {sender.error}', file=sys.stderr)
        return 1
    return result
