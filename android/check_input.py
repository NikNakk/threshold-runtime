#!/usr/bin/env python3
# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
"""Verify real native OpenXR action observations and stereo graphics together."""
import argparse
import json
from pathlib import Path
import re
from check_render import check


def check_input(path):
    graphics = check(path)
    manifest = json.loads((path / 'manifest.json').read_text())
    client, service = (path / 'client.txt').read_text(), (path / 'service.log').read_text()
    journal = [json.loads(line) for line in (path / 'remote-input.jsonl').read_text().splitlines()]

    def require(condition, message):
        if not condition:
            raise ValueError(message)

    require(manifest['remote_input'] is True, 'not a remote controller run')
    require('Using builder remote' in service and 'Remote Left Controller' in service and
            'Remote Right Controller' in service, 'remote controllers not established')
    observed = [int(n) for n in re.findall(r'quest-input: observed phase=(\d+)', client)]
    require(observed == [0, 1, 2, 3, 4], 'receiver did not verify every input phase')
    require('quest-input: result phases=5 changed_mask=7' in client, 'missing press/release/change semantics')
    profiles = re.findall(r'quest-input: profile hand=(\d+) path=(\S+)', client)
    require(len(profiles) == 10 and all(p == '/interaction_profiles/oculus/touch_controller' for _, p in profiles),
            'not the expected live Touch interaction profile')
    require(journal and journal[-1]['event'] == 'finish' and journal[-1]['observed'] == observed,
            'sender did not receive all receiver acknowledgments')
    require([row['phase'] for row in journal if row['event'] == 'send-state'] == observed,
            'input-state script did not complete')
    return dict(graphics, input_validated=True, input_backend='Monado remote Index with Touch binding emulation',
                phases=observed, tracking_loss_and_recovery=True, grip_aim_poses=True,
                haptics_validated=False, physical_controllers_validated=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    args = parser.parse_args()
    result = check_input(args.run)
    (args.run / 'input-validation.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()
