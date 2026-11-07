#!/usr/bin/env python3
# SPDX-License-Identifier: BSL-1.0
# Copyright 2026, Nick Kennedy
"""Check native IPC discovery survives the launcher's game-cache isolation.

Uses inert file fixtures and --dry-run; never loads Steam, a driver or Monado.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class NativeRuntimeDirectoryTest(unittest.TestCase):
    def test_native_environment_precedence(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            game = root / 'game-root'
            libs = root / 'libs'
            xrizer = root / 'xrizer'
            fixtures = [game / 'clone-manifest.json', libs / 'libraries.json',
                        xrizer / 'target/debug/libxrizer.dylib',
                        xrizer / 'tools/macos/run-vulkan-backend.py',
                        game / 'game/bin/linuxsteamrtarm64/libengine2.so',
                        root / 'host', root / 'loader']
            for path in fixtures:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b'inert dry-run fixture')
            cases = [({}, root / 'native-home/Library/Caches/monado'),
                     ({'XDG_CACHE_HOME': str(root / 'native-cache')},
                      root / 'native-cache/monado'),
                     ({'XDG_CACHE_HOME': str(root / 'native-cache'),
                       'XDG_RUNTIME_DIR': str(root / 'native-runtime')},
                      root / 'native-runtime')]
            for inherited, expected in cases:
                with self.subTest(inherited=inherited):
                    env = {k: v for k, v in os.environ.items()
                           if k not in ('XDG_CACHE_HOME', 'XDG_RUNTIME_DIR')}
                    env.update(HOME=str(root / 'native-home'), **inherited)
                    output = (root / 'output').resolve()
                    command = [sys.executable, str(Path(__file__).with_name('launch_xrizer.py')),
                               '--root', str(game), '--libs', str(libs), '--xrizer', str(xrizer),
                               '--host', str(root / 'host'), '--openxr-loader', str(root / 'loader'),
                               '--output', str(output), '--no-xr-runtime', '--dry-run',
                               '--memory-mb','16384']
                    run = subprocess.run(command, env=env, capture_output=True, text=True, check=True)
                    settings = json.loads(run.stdout)['environment']
                    self.assertNotIn('KL_FAULT_WAIT',settings)
                    self.assertNotIn('KL_FAULT_PEEK',settings)
                    diagnostic_env={**env,'KL_FAULT_WAIT':'1','KL_FAULT_PEEK':'512'}
                    diagnostic=subprocess.run(command,env=diagnostic_env,capture_output=True,text=True,check=True)
                    diagnostic_settings=json.loads(diagnostic.stdout)['environment']
                    self.assertEqual(diagnostic_settings['KL_FAULT_WAIT'],'1')
                    self.assertEqual(diagnostic_settings['KL_FAULT_PEEK'],'512')
                    for key,value in [('KL_FAULT_WAIT','yes'),('KL_FAULT_PEEK','15'),
                                      ('KL_FAULT_PEEK','513'),('KL_FAULT_PEEK','17'),('KL_FAULT_PEEK','many')]:
                        rejected=subprocess.run(command,env={**env,key:value},capture_output=True,text=True)
                        self.assertEqual(rejected.returncode,2)
                        self.assertFalse(output.exists())
                    self.assertEqual(settings['KL_MEM_TOTAL_MB'],'16384')
                    self.assertEqual(settings['XRIZER_API_TRACE'],'')
                    alternate=root/'optimized.dylib';alternate.write_bytes(b'inert optimized fixture')
                    traced=subprocess.run(command+['--xrizer-library',str(alternate),'--api-trace'],
                                          env=env,capture_output=True,text=True,check=True)
                    traced=json.loads(traced.stdout)
                    self.assertEqual(traced['environment']['XRIZER_VRCLIENT'],str(alternate.resolve()))
                    self.assertEqual(traced['environment']['XRIZER_API_TRACE'],str(output/'xrizer-api.csv'))
                    self.assertEqual(traced['binaries']['xrizer']['path'],str(alternate.resolve()))
                    self.assertNotEqual(traced['binaries']['xrizer']['sha256'],
                                        json.loads(run.stdout)['binaries']['xrizer']['sha256'])
                    self.assertEqual(json.loads(run.stdout)['guest_memory_mb_requested'],16384)
                    self.assertEqual(json.loads(run.stdout)['guest_memory_source'],'explicit')
                    self.assertEqual(settings['XDG_RUNTIME_DIR'], str(expected))
                    self.assertEqual(settings['XDG_CACHE_HOME'], str(output / 'cache'))
                    self.assertEqual(settings['XDG_CONFIG_HOME'], str(output / 'config'))
                    self.assertEqual(settings['FONTCONFIG_FILE'],str(output/'config/fonts.conf'))
                    self.assertEqual(settings['FONTCONFIG_PATH'],str(output/'config'))
                    self.assertFalse(output.exists())
                    manifest=json.loads(run.stdout)
                    self.assertTrue(manifest['extended_dynamic_state3_disabled'])
                    self.assertTrue(manifest['sample_locations_compat'])
                    self.assertEqual(settings['KL_VK_SAMPLE_LOCATIONS_COMPAT'],'1')
                    self.assertIn('-vulkan_disable_ext_dynamic_state_3',manifest['command'])
                    for bad_memory in ['0','-1','2147483648']:
                        bad=subprocess.run(command+['--memory-mb',bad_memory],env=env,
                                           capture_output=True,text=True)
                        self.assertEqual(bad.returncode,2)
                        self.assertFalse(output.exists())
                    for driver, policy, disabled in [('moltenvk','enabled',False),
                                                      ('kosmickrisp','auto',False),
                                                      ('kosmickrisp','disabled',True)]:
                        selected=subprocess.run(command+['--driver',driver,
                                                         '--extended-dynamic-state3',policy],
                                                env=env,capture_output=True,text=True,check=True)
                        selected=json.loads(selected.stdout)
                        self.assertEqual(selected['extended_dynamic_state3_disabled'],disabled)
                        self.assertFalse(selected['sample_locations_compat'])
                        for policy, on in [('enabled',True),('disabled',False)]:
                            override=subprocess.run(command+['--driver',driver,
                                '--sample-locations-compat',policy],env=env,capture_output=True,
                                text=True,check=True)
                            override=json.loads(override.stdout)
                            self.assertEqual(override['sample_locations_compat'],on)
                            self.assertEqual(override['environment']['KL_VK_SAMPLE_LOCATIONS_COMPAT'],str(int(on)))
                        self.assertEqual('-vulkan_disable_ext_dynamic_state_3' in selected['command'],disabled)


if __name__ == '__main__':
    unittest.main()
