#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright 2026, Nick Kennedy
"""Tests for threshold-run with a fake workspace, a fake installed Monado and a stub host.

  python3 launch/test_threshold_run.py
"""
import contextlib
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import plistlib
import shutil
import signal
import subprocess
import tempfile
import unittest
from unittest import mock

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('threshold_run', HERE / 'threshold_run.py')
tr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tr)

STUB = r'''#!/bin/sh
# A host that records how it was started, then behaves as $STUB_MODE says.
echo started > "$STUB_MARKER"
env | LC_ALL=C sort > "$STUB_MARKER.env"
for a in "$@"; do printf '%s\n' "$a"; done > "$STUB_MARKER.args"
case "$STUB_MODE" in
  segv) kill -SEGV $$ ;;
  stubborn) trap '' TERM; sleep 30 ;;
  sleep) sleep 30 ;;
  fault) echo "[klepton] fault: guest died" ;;
esac
exit 0
'''


class Fixture:
    def __init__(self):
        self.dir = Path(tempfile.mkdtemp(prefix='threshold-run-test-'))
        self.ws = self.dir / 'workspace'
        (self.ws / 'runs').mkdir(parents=True)
        self.profiles = self.dir / 'profiles'
        self.profiles.mkdir()
        self.host = self.dir / 'fakehost'
        self.host.write_text(STUB)
        self.host.chmod(0o755)
        self.marker = self.dir / 'marker'
        root = self.ws / 'game'
        (root / 'cfg').mkdir(parents=True)
        (root / 'clone-manifest.json').write_text('{}')
        (root / 'cfg/settings.cfg').write_text('original')
        libs = self.ws / 'libs'
        libs.mkdir()
        (libs / 'libraries.json').write_text('{}')
        # Fake installed Monado: matching tags, a LaunchAgent with settings.
        monado = self.dir / 'monado'
        (monado / 'bin').mkdir(parents=True)
        (monado / 'lib').mkdir()
        (monado / 'share/openxr/1').mkdir(parents=True)
        for f in (monado / 'bin/monado-service', monado / 'lib/libopenxr_monado.dylib'):
            f.write_bytes(b'xx\0v25.1.0-1-gabcdef1\0yy')
        (monado / 'share/openxr/1/openxr_monado.json').write_text(
            json.dumps({'runtime': {'library_path': '../../../lib/libopenxr_monado.dylib'}}))
        self.agent = self.dir / 'agent.plist'
        self.agent.write_bytes(plistlib.dumps({'EnvironmentVariables': {
            'XRT_MACOS_PRESENTER': 'wsi', 'PSVR2_SENSE_6DOF': '1', 'XRT_MACOS_REFRESH_RATE_HZ': '90'}}))
        self.patches = [mock.patch.object(tr, 'MONADO', monado), mock.patch.object(tr, 'MONADO_AGENT', self.agent),
                        mock.patch('managed_stack.DEFAULT_SELECTION', self.dir / 'selected-stack.json'),
                        mock.patch.object(tr, 'MONADO_LOGS', self.dir / 'logs'),
                        mock.patch.object(tr, 'running', lambda name: False),
                        mock.patch.object(tr, 'monado_services', lambda: []),
                        mock.patch.object(tr, 'host_memory_mb', lambda: 4096),
                        mock.patch.dict(os.environ, {'THRESHOLD_WORKSPACE': str(self.ws),
                                                     'THRESHOLD_PROFILES': str(self.profiles),
                                                     'STUB_MARKER': str(self.marker)})]
        for p in self.patches:
            p.start()

    def profile(self, **overrides):
        p = {'schema': tr.SCHEMA, 'id': 'demo', 'title': 'Demo', 'guest': 'linux',
             'components': {'host': str(self.host)},
             'parameters': {'level': {'type': 'int', 'default': 3, 'choices': [1, 2, 3]},
                            'volume': {'type': 'float', 'default': None, 'min': 0, 'max': 1}},
             'linux': {'root': '${workspace}/game', 'libs': '${workspace}/libs',
                       'arguments': ['+level', '${param.level}'],
                       'optional_arguments': [{'parameter': 'volume', 'arguments': ['+volume', '${param.volume}']}]},
             'environment': {'DEMO_LIB': '${component.host}', 'DEMO_RUN': '${run}/x',
                             'DEMO_DEFAULT': '${env.DEMO_UNSET:-fallback}', 'STUB_MODE': '${env.STUB_MODE_WANTED:-}'},
             'monado': {'requires': {'XRT_MACOS_PRESENTER': 'wsi'}, 'mirror': ['XRT_MACOS_REFRESH_RATE_HZ']},
             'restore_files': ['${linux.root}/cfg/settings.cfg'], 'record_session': True}
        p.update(overrides)
        (self.profiles / f"{p['id']}.json").write_text(json.dumps(p))
        return p

    def run(self, *argv, mode=''):
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.dict(os.environ, {'STUB_MODE_WANTED': mode}), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err), \
                mock.patch('sys.stdin', io.StringIO('')):
            try:
                code = tr.main(list(argv))
            except SystemExit as e:
                code = e.code
        return code, out.getvalue(), err.getvalue()

    def close(self):
        for p in reversed(self.patches):
            p.stop()
        shutil.rmtree(self.dir, ignore_errors=True)


class ThresholdRun(unittest.TestCase):
    def setUp(self):
        self.f = Fixture()
        self.f.profile()

    def tearDown(self):
        # Restore default signal handlers the runs installed.
        for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(sig, signal.SIG_DFL if sig != signal.SIGINT else signal.default_int_handler)
        self.f.close()

    def test_dry_run_never_starts_the_host_wherever_it_is(self):
        for argv in (['demo', '--dry-run'], ['--dry-run', 'demo'], ['demo', '--set', 'level=2', '--dry-run'],
                     ['demo', '--dry-run', '--', '+map', 'x']):
            code, out, err = self.f.run(*argv)
            self.assertEqual(code, 0, argv)
            self.assertFalse(self.f.marker.exists(), f'host started for {argv}')
            self.assertIn('Checks passed', err)

    def test_check_all_is_read_only_and_continues_after_profile_errors(self):
        code, out, err = self.f.run('--check-all', '--json')
        self.assertEqual(code, 0, err)
        entry, = json.loads(out)
        self.assertEqual(entry['problems'], [])
        self.assertIn('dependency_resolution', entry)
        self.assertNotIn('environment', entry)
        (self.f.profiles / 'broken.json').write_text('{')
        self.f.profile(id='missing', components={'host': str(self.f.dir / 'unavailable')})
        code, out, err = self.f.run('--check-all', '--json')
        self.assertEqual(code, 1, err)
        problems = {entry['id']: entry['problems'] for entry in json.loads(out)}
        self.assertTrue(problems['broken'])
        self.assertTrue(problems['missing'])
        self.assertFalse(problems['demo'])
        self.assertFalse(self.f.marker.exists())
        self.assertFalse(list((self.f.ws / 'runs').iterdir()))
        self.assertEqual(self.f.run('--check-all', 'demo')[0], 2)

    def test_arguments_only_after_double_dash(self):
        code, out, _ = self.f.run('demo', '--dry-run', '--', '--dry-run', '+map', 'x')
        plan = json.loads(out)
        self.assertEqual(plan['command'][-3:], ['--dry-run', '+map', 'x'])
        code, out, _ = self.f.run('demo', '--dry-run')
        self.assertEqual(json.loads(out)['command'][-2:], ['+level', '3'])

    def test_plan_environment(self):
        with mock.patch.dict(os.environ, {'KK_SECRET_DRIVER': 'x', 'XRT_SOMETHING': 'y', 'PATH': '/bin'}):
            _, out, _ = self.f.run('demo', '--dry-run', '--set', 'volume=0.25', '--env', 'EXTRA=1')
            plan = json.loads(out)
            env = plan['environment']
            self.assertEqual(env['DEMO_LIB'], str(self.f.host.resolve()))
            self.assertTrue(env['DEMO_RUN'].endswith('/x'))
            self.assertEqual(env['DEMO_DEFAULT'], 'fallback')
            self.assertEqual(env['XRT_MACOS_REFRESH_RATE_HZ'], '90')   # mirrored from the service
            self.assertTrue(env['XRT_SESSION_RECORD_DIR'].endswith('/session'))
            self.assertEqual(env['EXTRA'], '1')
            self.assertEqual(plan['command'][-4:], ['+level', '3', '+volume', '0.25'])
            inherited = tr.inherited_environment(dict(os.environ))
            self.assertNotIn('KK_SECRET_DRIVER', inherited)
            self.assertNotIn('XRT_SOMETHING', inherited)
            self.assertEqual(inherited['PATH'], '/bin')

    def test_parameter_validation(self):
        code, _, err = self.f.run('demo', '--dry-run', '--set', 'level=9')
        self.assertEqual(code, 2)
        self.assertIn('not one of', err)
        code, _, err = self.f.run('demo', '--dry-run', '--set', 'nope=1')
        self.assertEqual(code, 2)

    def test_problems_stop_the_run(self):
        self.f.profile(monado={'requires': {'XRT_MACOS_PRESENTER': 'native'}})
        status = self.f.dir / 'status.jsonl'
        code, _, err = self.f.run('demo', '--status-file', str(status))
        self.assertEqual(code, 2)
        self.assertIn('needs native', err)
        self.assertFalse(self.f.marker.exists())
        self.assertEqual(json.loads(status.read_text().splitlines()[-1])['event'], 'problems')

    def test_normal_run(self):
        status = self.f.dir / 'status.jsonl'
        cfg = self.f.ws / 'game/cfg/settings.cfg'
        out_dir = (self.f.ws / 'runs/one').resolve()
        code, out, _ = self.f.run('demo', '--output', str(out_dir), '--status-file', str(status), '--', '+map', 'x')
        self.assertEqual(code, 0)
        self.assertTrue(self.f.marker.exists())
        args = (self.f.dir / 'marker.args').read_text().split('\n')
        self.assertEqual(args[:2], ['--run-constrained', '--libdir'])
        self.assertIn('+map', args)
        events = [json.loads(l)['event'] for l in status.read_text().splitlines()]
        self.assertEqual(events, ['started', 'exited'])
        record = json.loads((out_dir / 'run.json').read_text())
        self.assertEqual((record['exit_code'], record['crashed']), (0, False))
        self.assertTrue(record['files_restored'])
        self.assertEqual(cfg.read_text(), 'original')
        self.assertTrue((out_dir / 'config/fonts.conf').is_file())
        self.assertTrue((out_dir / 'session').is_dir())
        child_env = (self.f.dir / 'marker.env').read_text()
        self.assertIn(f'VERANTYX_GUEST_HOME={out_dir}/state/guest-home', child_env)

    def test_package_snapshot_override_and_hashes_reach_run_record(self):
        import package_store as ps
        root = self.f.dir / 'packages'
        recipe = {'monado_build_tag': 'v25.1.0-1-gabcdef1', 'packages': [
            {'name': 'monado', 'files': {'lib/runtime': str(tr.MONADO / 'lib/libopenxr_monado.dylib')},
             'generated_json': {'runtime.json': {'runtime': {'library_path': 'lib/runtime'}}},
             'bindings': {'common': {'monado_client_manifest': 'runtime.json'}}},
            {'name': 'host', 'files': {'bin/host': str(self.f.host)},
             'bindings': {'linux': {'host': 'bin/host'}}}]}
        older = ps.snapshot_stack(root, recipe)
        self.f.host.write_text(STUB + '\n# newer build\n')
        newer = ps.snapshot_stack(root, recipe)
        ps.override_app(root, 'demo', 'host', older['id'], 'previous working host')
        selection = self.f.dir / 'selection.json'
        ps.atomic_json(selection, newer)
        self.f.profile(components={}, shared_components=['host', 'monado_client_manifest'])
        out_dir = self.f.ws / 'runs/package-test'
        code, _, err = self.f.run('demo', '--stack', str(selection), '--output', str(out_dir))
        self.assertEqual(code, 0, err)
        record = ps.read_json(out_dir / 'run.json')
        self.assertEqual(record['launch_stack']['packages']['host'], older['packages']['host'])
        self.assertEqual(record['launch_stack']['app_package_overrides']['host']['reason'], 'previous working host')
        self.assertEqual(record['dependency_resolution']['components']['host']['source'], 'app_override')
        self.assertEqual(record['dependency_resolution']['components']['monado_client_manifest']['source'], 'shared_stack')
        host = Path(record['components']['host'])
        self.assertEqual(host, Path(older['native']['guest_components']['linux']['host']))
        self.assertEqual(ps.digest_file(host), ps.package_manifest(root, 'host', older['packages']['host'])['files']['bin/host']['sha256'])

    def test_crash_by_signal(self):
        status = self.f.dir / 'status.jsonl'
        code, _, _ = self.f.run('demo', '--output', str(self.f.ws / 'runs/two'), '--status-file', str(status),
                                mode='segv')
        self.assertEqual(code, 128 + signal.SIGSEGV)
        last = json.loads(status.read_text().splitlines()[-1])
        self.assertEqual((last['signal'], last['crashed']), (signal.SIGSEGV, True))

    def test_guest_fault_marker_is_a_crash(self):
        code, _, _ = self.f.run('demo', '--output', str(self.f.ws / 'runs/three'), mode='fault')
        record = json.loads((self.f.ws / 'runs/three/run.json').read_text())
        self.assertTrue(record['crashed'])

    def test_timeout_escalates_to_kill(self):
        code, _, _ = self.f.run('demo', '--output', str(self.f.ws / 'runs/four'), '--timeout', '1', mode='stubborn')
        self.assertEqual(code, 124)
        record = json.loads((self.f.ws / 'runs/four/run.json').read_text())
        self.assertEqual(record['stopped_by'], 'timeout')
        self.assertFalse(record['crashed'])

    def test_component_sets_and_overrides(self):
        other = self.f.dir / 'otherhost'
        shutil.copy(self.f.host, other)
        self.f.profile(component_sets={'alt': {'host': str(other)}})
        _, out, _ = self.f.run('demo', '--dry-run', '--components', 'alt')
        self.assertEqual(json.loads(out)['components']['host'], str(other.resolve()))
        code, _, err = self.f.run('demo', '--dry-run', '--components', 'missing')
        self.assertEqual(code, 2)

    def test_android_pin_is_checked(self):
        app = self.f.ws / 'app'
        (app / 'lib/arm64-v8a').mkdir(parents=True)
        (app / 'AndroidManifest.xml').write_text('<manifest package="org.example.app"/>')
        (app / 'lib/arm64-v8a/libmain.so').write_text('x')
        apk = self.f.ws / 'app.apk'
        apk.write_bytes(b'apk')
        pin = self.f.dir / 'pin.json'
        pin.write_text(json.dumps({'package': 'org.example.app', 'target': 'demoapp', 'release': '1',
                                   'sha256': hashlib.sha256(b'apk').hexdigest()}))
        self.f.profile(id='quest', guest='android', linux=None,
                       android={'pin': str(pin), 'app_root': str(app), 'apk': str(apk), 'loader': '/x/loader',
                                'files': ['${android.app_root}/lib/arm64-v8a/libmain.so']},
                       restore_files=[], record_session=False)
        code, out, err = self.f.run('quest', '--dry-run')
        self.assertEqual(code, 0, err)
        command = json.loads(out)['command']
        self.assertEqual(command[1:6], ['--loader', '/x/loader', '--unity-app', 'demoapp', str(app)])
        apk.write_bytes(b'other')
        code, out, err = self.f.run('quest', '--dry-run')
        self.assertIn('does not match its pin', err)

    def test_android_run_stages_obb_and_checks_its_receipt(self):
        fixture = self.f
        apk = fixture.dir / 'app.apk'
        apk.write_bytes(b'apk')
        (fixture.dir / 'AndroidManifest.xml').write_text('<manifest package="org.example.app"/>')
        pin = fixture.dir / 'pin.json'
        pin.write_text(json.dumps({'package': 'org.example.app', 'target': 'demoapp', 'release': '1',
                                   'version_code': 42, 'sha256': tr.sha256(apk)}))
        obb = fixture.dir / 'main.42.org.example.app.obb'
        obb.write_bytes(b'assets')
        fixture.profile(id='quest', guest='android', linux=None, restore_files=[], record_session=False,
                        android={'pin': str(pin), 'app_root': str(fixture.dir), 'apk': str(apk), 'loader': '/x/loader',
                                 'obb': {'path': str(obb), 'bytes': 6, 'sha256': tr.sha256(obb)}})
        run = fixture.ws / 'runs' / 'paired'
        code, _, err = fixture.run('quest', '--output', str(run), '--dry-run')
        self.assertEqual(code, 0, err)
        self.assertFalse(run.exists())
        code, _, err = fixture.run('quest', '--output', str(run))
        self.assertEqual(code, 0, err)
        staged = run / 'userdata' / 'obb' / obb.name
        self.assertEqual(staged.read_bytes(), b'assets')
        self.assertEqual(staged.resolve(), obb.resolve())
        # A profile's own folder keeps saves between runs, and restaging the asset file is harmless.
        saves = fixture.dir / 'saves'
        fixture.profile(id='quest', guest='android', linux=None, restore_files=[], record_session=False,
                        android={'pin': str(pin), 'app_root': str(fixture.dir), 'apk': str(apk), 'loader': '/x/loader',
                                 'userdata': str(saves),
                                 'obb': {'path': str(obb), 'bytes': 6, 'sha256': tr.sha256(obb)}})
        for name in ('first', 'second'):
            code, _, err = fixture.run('quest', '--output', str(fixture.ws / 'runs' / name))
            self.assertEqual(code, 0, err)
            self.assertFalse((fixture.ws / 'runs' / name / 'userdata').exists())
            self.assertEqual((saves / 'obb' / obb.name).resolve(), obb.resolve())
            if name == 'first':
                (saves / 'progress').write_text('level 3')
        self.assertEqual((saves / 'progress').read_text(), 'level 3')
        obb.write_bytes(b'edited')
        code, _, err = fixture.run('quest', '--output', str(fixture.ws / 'runs' / 'modified'))
        self.assertEqual(code, 2, err)
        self.assertIn('does not match its import receipt', err)


class AndroidFoveation(unittest.TestCase):
    def test_angular_options_share_the_launcher_profile(self):
        env = {'MESA_KK_EXPERIMENTAL': 'custom_border,other'}
        tr.android_foveation_environment(
            {'foveation': 'angular', 'centre': 'tracked', 'strength': 'fewest',
             'falloff': 'gaussian-clamped', 'sigma': 20.74}, env)
        self.assertEqual(env['QXR_FOVEATION_STRENGTH'], '0.25,7,18,2')
        self.assertEqual(env['QXR_FOVEATION_SIGMA'], '20.74')
        self.assertEqual(env['KK_IMPLICIT_MULTIVIEW'], '1')
        self.assertEqual(env['MESA_KK_EXPERIMENTAL'], 'custom_border,other,fdm_rate')

    def test_invalid_profile_combinations_fail_before_launch(self):
        for values in ({'foveation': 'fb-high', 'falloff': 'gaussian-core'},
                       {'foveation': 'angular', 'sigma': 20.0},
                       {'foveation': 'angular', 'falloff': 'gaussian-core', 'sigma': float('nan')}):
            with self.subTest(values=values), self.assertRaises(tr.ProfileError):
                tr.android_foveation_environment(values, {})


class RealProfiles(unittest.TestCase):
    def test_every_profile_expands(self):
        with mock.patch.dict(os.environ, {'THRESHOLD_PROFILES': str(HERE.parent / 'profiles')}):
            profiles = tr.list_profiles()
        self.assertTrue(profiles)
        for profile in profiles:
            with self.subTest(profile=profile['id']), tempfile.TemporaryDirectory() as tmp, \
                    mock.patch.object(tr, 'running', lambda name: True), \
                    mock.patch.object(tr, 'check_installed_monado', lambda p, problems, facts: None):
                with mock.patch.dict(os.environ, {'THRESHOLD_PROFILES': str(HERE.parent / 'profiles')}):
                    p = tr.load_profile(profile['id'])
                    plan = tr.build_plan(p, Path(tmp) / 'run', {}, None, {}, {}, [], dict(os.environ))
                self.assertTrue(plan['command'])
                self.assertNotIn('${', json.dumps(plan['environment']))
                self.assertNotIn('${', json.dumps(plan['command']))


class ManagedStack(unittest.TestCase):
    def setUp(self):
        self.f = Fixture()
        self.old = self.f.dir / 'old-xrizer'
        self.managed = self.f.dir / 'managed-xrizer'
        self.managed.write_text('selected release')
        self.f.profile(components={'host': str(self.f.host), 'xrizer': str(self.old)})
        self.stack = self.f.dir / 'stack.json'
        self.selection = {'schema': 'threshold-xr/launch-stack-1', 'id': 'test-stack',
                          'monado_build_tag': 'v25.1.0-1-gabcdef1',
                          'native': {'components': {'xrizer': str(self.managed)},
                                     'runtime_json': str(tr.MONADO / 'share/openxr/1/openxr_monado.json')},
                          'provenance': [{'component': 'xrizer', 'commit': 'a' * 40}]}
        self.selection['framework_runner'] = str(self.f.dir / 'packaged/bin/threshold-run')
        self.stack.write_text(json.dumps(self.selection))

    def tearDown(self):
        self.f.close()

    def test_shared_service_driver_replaces_only_the_legacy_workspace_requirement(self):
        saved = json.loads((HERE.parent / 'profiles/alyx.json').read_text())
        profile = {'shared_components': ['kk_icd'], 'monado': saved['monado']}
        scope = {'workspace': self.f.ws, 'component.kk_icd': '/client-only.json'}
        native = {'components': {'kk_icd': '/shared.json'}}
        expected = tr.service_requirements(profile, scope, native)
        self.assertEqual(expected['VK_DRIVER_FILES'], '/shared.json')
        self.assertNotIn('XRT_MACOS_WSI_PASSTHROUGH', expected)
        self.assertIn('XRT_MACOS_WSI_PASSTHROUGH', saved['monado']['mirror'])
        # Retain explicit requirements in existing user profiles.
        profile['monado']['requires']['XRT_MACOS_WSI_PASSTHROUGH'] = '0'
        self.assertEqual(tr.service_requirements(profile, scope, native)['XRT_MACOS_WSI_PASSTHROUGH'], '0')
        self.assertIn('/build/kk-integration/', tr.service_requirements(profile, scope, {})['VK_DRIVER_FILES'])
        profile['monado']['requires']['VK_DRIVER_FILES'] = '/explicit.json'
        self.assertEqual(tr.service_requirements(profile, scope, native)['VK_DRIVER_FILES'], '/explicit.json')

    def test_listing_and_dry_run_use_same_selected_component(self):
        code, out, err = self.f.run('--stack', str(self.stack), '--list', '--json')
        self.assertEqual(code, 0, err)
        entry = json.loads(out)[0]
        self.assertEqual(entry['components']['xrizer']['path'], str(self.managed.resolve()))
        code, out, err = self.f.run('demo', '--stack', str(self.stack), '--dry-run')
        self.assertEqual(code, 0, err)
        plan = json.loads(out)
        self.assertEqual(plan['components']['xrizer'], str(self.managed.resolve()))
        self.assertEqual(plan['components']['host'], str(self.f.host.resolve()))
        self.assertEqual(plan['launch_stack']['id'], 'test-stack')
        self.assertFalse(plan['problems'], plan['problems'])
        resolution = plan['dependency_resolution']
        self.assertEqual(entry['dependency_resolution'], resolution)
        self.assertEqual(resolution['stack'], {'id': 'test-stack', 'path': str(self.stack.resolve())})
        self.assertEqual(resolution['runner'], {'path': str((tr.RUNTIME / 'bin/threshold-run').resolve()),
                                               'framework_runner': self.selection['framework_runner']})
        self.assertEqual(resolution['components'], {
            'host': {'path': str(self.f.host.resolve()), 'source': 'profile'},
            'xrizer': {'path': str(self.managed.resolve()), 'source': 'shared_stack'},
        })

    def test_component_set_and_cli_overrides_report_final_source(self):
        self.f.profile(components={'host': str(self.f.host), 'xrizer': str(self.old)},
                       component_sets={'developer': {'xrizer': str(self.old)}})
        flags = ('demo', '--stack', str(self.stack), '--dry-run', '--components', 'developer')
        code, out, err = self.f.run(*flags)
        self.assertEqual(code, 0, err)
        self.assertEqual(json.loads(out)['dependency_resolution']['components']['xrizer'],
                         {'path': str(self.old.resolve()), 'source': 'component_set'})
        code, out, err = self.f.run(*flags, '--component', f'xrizer={self.managed}')
        self.assertEqual(code, 0, err)
        self.assertEqual(json.loads(out)['dependency_resolution']['components']['xrizer'],
                         {'path': str(self.managed.resolve()), 'source': 'cli_override'})

    def test_package_provenance_reports_only_selected_component_paths(self):
        root = self.f.dir / 'package-store'
        xrizer = root / 'packages/xrizer/immutable-id/payload/lib/libxrizer.dylib'
        xrizer.parent.mkdir(parents=True)
        xrizer.touch()
        self.selection.update(package_store=str(root), packages={'xrizer': {'id': 'immutable-id'}},
                              app_package_overrides={'xrizer': {'reason': 'private note'}},
                              local_build_overrides={'alyxHost': str(self.f.host)})
        self.selection['native']['components']['xrizer'] = str(xrizer)
        self.selection['native']['guest_components'] = {'linux': {'host': str(self.f.host)}}
        with mock.patch.object(tr, 'effective_stack', return_value=self.selection), \
                mock.patch.dict(os.environ, {'TEST_PRIVATE_VAR': 'private env value'}):
            entry = tr.describe_profile(tr.load_profile('demo'), self.selection)
        resolution = entry['dependency_resolution']
        self.assertEqual(resolution['components'], {
            'host': {'path': str(self.f.host.resolve()), 'source': 'local_build'},
            'xrizer': {'path': str(xrizer.resolve()), 'source': 'app_override'},
        })
        self.assertNotIn('private note', json.dumps(resolution))
        self.assertNotIn('private env value', json.dumps(resolution))

    def test_shared_component_defaults_and_selected_scope_in_listing(self):
        self.f.profile(components={'host': '${monado.runtime_json}'}, shared_components=['xrizer'])
        profile = tr.load_profile('demo')
        resolution = tr.describe_profile(profile, None)['dependency_resolution']
        self.assertIsNone(resolution['stack'])
        self.assertEqual(resolution['components']['xrizer']['source'], 'default')
        resolution = tr.describe_profile(profile, self.selection)['dependency_resolution']
        self.assertEqual(resolution['components']['host']['path'],
                         str(Path(self.selection['native']['runtime_json']).resolve()))

    def test_mismatched_service_blocks_launch_without_starting_host(self):
        self.selection['monado_build_tag'] = 'v25.1.0-2-g1234567'
        self.stack.write_text(json.dumps(self.selection))
        code, out, err = self.f.run('demo', '--stack', str(self.stack))
        self.assertEqual(code, 2)
        self.assertIn('activate a matching service', err)
        self.assertFalse(self.f.marker.exists())

    def test_relocated_service_client_is_used_without_a_stack(self):
        relocated = self.f.dir / 'relocated-monado'
        shutil.copytree(tr.MONADO, relocated)
        agent = plistlib.loads(self.f.agent.read_bytes())
        agent['ProgramArguments'] = [str(relocated / 'bin/monado-service')]
        self.f.agent.write_bytes(plistlib.dumps(agent))
        shutil.rmtree(tr.MONADO)
        self.f.profile(environment={'CLIENT_MANIFEST': '${monado.runtime_json}'})
        code, out, err = self.f.run('demo', '--dry-run')
        self.assertEqual(code, 0, err)
        plan = json.loads(out)
        manifest = str(relocated.resolve() / 'share/openxr/1/openxr_monado.json')
        self.assertEqual(plan['environment']['XR_RUNTIME_JSON'], manifest)
        self.assertEqual(plan['environment']['CLIENT_MANIFEST'], manifest)
        self.assertFalse(plan['problems'], plan['problems'])

    def test_run_report_hashes_the_selected_client(self):
        library = self.f.dir / 'selected-client.dylib'
        library.write_bytes(b'selected client\0v25.1.0-1-gabcdef1\0')
        manifest = self.f.dir / 'selected-client.json'
        manifest.write_text(json.dumps({'runtime': {'library_path': library.name}}))
        self.selection['native']['runtime_json'] = str(manifest)
        self.stack.write_text(json.dumps(self.selection))
        output = self.f.ws / 'runs' / 'selected-client'
        code, _, err = self.f.run('demo', '--stack', str(self.stack), '--output', str(output))
        self.assertEqual(code, 0, err)
        report = json.loads((output / 'run.json').read_text())
        self.assertEqual(report['environment']['XR_RUNTIME_JSON'], str(manifest))
        self.assertEqual(report['dependency_resolution']['components']['xrizer'],
                         {'path': str(self.managed.resolve()), 'source': 'shared_stack'})
        self.assertEqual(report['monado_service']['runtime'], str(library.resolve()))
        self.assertEqual(report['monado_service']['runtime_sha256'], tr.sha256(library))

    def test_profile_client_overrides_stack_client_only_with_matching_service(self):
        library = self.f.dir / 'profile-client.dylib'
        library.write_bytes(b'xx\0v25.1.0-1-gabcdef1\0yy')
        manifest = self.f.dir / 'profile-client.json'
        manifest.write_text(json.dumps({'runtime': {'library_path': library.name}}))
        self.f.profile(monado={'client_runtime': str(manifest)})
        code, out, err = self.f.run('demo', '--stack', str(self.stack), '--dry-run')
        self.assertEqual(code, 0, err)
        plan = json.loads(out)
        self.assertEqual(plan['environment']['XR_RUNTIME_JSON'], str(manifest.resolve()))
        self.assertEqual(plan['monado_service']['runtime'], str(library.resolve()))
        self.assertFalse(plan['problems'], plan['problems'])
        library.write_bytes(b'xx\0v25.1.0-2-g1234567\0yy')
        code, _, err = self.f.run('demo', '--stack', str(self.stack))
        self.assertEqual(code, 2)
        self.assertIn('profile Monado client', err)
        self.assertFalse(self.f.marker.exists())

    def test_missing_selected_file_does_not_fall_back_to_workspace(self):
        self.managed.unlink()
        code, out, err = self.f.run('--stack', str(self.stack), '--list', '--json')
        self.assertEqual(code, 2)
        self.assertIn('Missing or invalid managed', err)

    def test_corrupt_stack_is_reported(self):
        self.stack.write_text('{')
        code, out, err = self.f.run('demo', '--stack', str(self.stack))
        self.assertEqual(code, 2)
        self.assertIn('Cannot read launch stack', err)


if __name__ == '__main__':
    unittest.main()
