# SPDX-License-Identifier: MIT
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

from native_provenance import create_provenance, sha256_file, sha256_tree


def make_repo(path):
    path.mkdir()
    subprocess.run(['git', 'init', '-q', str(path)], check=True)
    subprocess.run(['git', '-C', str(path), 'config', 'user.email', 'test@example.invalid'], check=True)
    subprocess.run(['git', '-C', str(path), 'config', 'user.name', 'Test'], check=True)
    (path / 'source.txt').write_text('fixture source\n')
    subprocess.run(['git', '-C', str(path), 'add', '.'], check=True)
    subprocess.run(['git', '-C', str(path), 'commit', '-qm', 'fixture'], check=True)
    return subprocess.check_output(['git', '-C', str(path), 'rev-parse', 'HEAD'], text=True).strip()


class NativeProvenanceTests(unittest.TestCase):
    def test_records_actual_heads_and_fetched_patch_inputs(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            kl, xr = root / 'Klepton', root / 'OpenXR'
            kl_head, xr_head = make_repo(kl), make_repo(xr)
            patch = root / 'klepton-local.patch'
            patch.write_bytes(b'patch fixture\n')
            patches = root / 'patches'
            (patches / 'nested').mkdir(parents=True)
            (patches / 'apply.py').write_bytes(b'apply fixture\n')
            (patches / 'nested' / 'fix.inc').write_bytes(b'fix fixture\n')

            first = create_provenance(kl, 'fetched', xr, 'fetched', patch, patches)
            self.assertEqual(first, {
                'schema_version': 1,
                'inputs': {
                    'klepton': {'source': 'fetched', 'commit': kl_head,
                                'patch_sha256': sha256_file(patch),
                                'patch_tree_sha256': sha256_tree(patches)},
                    'openxr': {'source': 'fetched', 'commit': xr_head},
                },
            })
            moved = patches.rename(root / 'moved')
            self.assertEqual(first['inputs']['klepton']['patch_tree_sha256'], sha256_tree(moved))
            patches = moved
            (patches / 'nested' / 'fix.inc').write_bytes(b'changed\n')
            self.assertNotEqual(first['inputs']['klepton']['patch_tree_sha256'], sha256_tree(patches))

    def test_release_pins_both_patch_inputs(self):
        release = Path(__file__).resolve().parent
        pin = json.loads((release / 'native-inputs.json').read_text())['klepton']
        self.assertEqual(pin['patch_sha256'], sha256_file(release / pin['patch']))
        self.assertEqual(pin['patch_tree_sha256'], sha256_tree(release.parent / 'linux/klepton-patches'))

    def test_explicit_klepton_has_no_claimed_applied_patches(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            kl, xr = root / 'Klepton', root / 'OpenXR'
            kl_head, xr_head = make_repo(kl), make_repo(xr)
            patch, patches = root / 'patch', root / 'patches'
            patch.write_text('patch')
            patches.mkdir()
            result = create_provenance(kl, 'explicit', xr, 'explicit', patch, patches)
            self.assertEqual(result['inputs']['klepton'], {'source': 'explicit', 'commit': kl_head})
            self.assertEqual(result['inputs']['openxr'], {'source': 'explicit', 'commit': xr_head})
            output = root / 'build-provenance.json'
            output.write_text(json.dumps(result, indent=2, sort_keys=True) + '\n')
            self.assertEqual(json.loads(output.read_text()), result)


if __name__ == '__main__':
    unittest.main()
