#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Discovery tests for the Threshold XR package backend."""
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import package_backend


class BackendDiscoveryTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.home = Path(self.temporary.name)
        self.environment = patch.dict(os.environ, {'HOME': str(self.home)}, clear=False)
        self.environment.start()
        self.addCleanup(self.environment.stop)
        os.environ.pop('THRESHOLD_PACKAGE_MANAGER', None)

    def add_backend(self, path):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('# test helper\n')
        path.with_name('package_store.py').write_text('# test store\n')
        return path.resolve()

    def test_prefers_installed_backend(self):
        installed = self.add_backend(self.home / 'Library/Application Support/Threshold XR/Tools/PackageManager/threshold_packages.py')
        self.add_backend(self.home / 'Code/Threshold XR/Sources/ThresholdCore/Resources/PackageManager/threshold_packages.py')

        self.assertEqual(package_backend.backend_script(), installed)

    def test_finds_moved_checkout_before_legacy_location(self):
        current = self.add_backend(self.home / 'Code/Threshold XR/Sources/ThresholdCore/Resources/PackageManager/threshold_packages.py')
        self.add_backend(self.home / 'Threshold XR/Sources/ThresholdCore/Resources/PackageManager/threshold_packages.py')

        self.assertEqual(package_backend.backend_script(), current)

    def test_finds_legacy_checkout(self):
        legacy = self.add_backend(self.home / 'Threshold XR/Sources/ThresholdCore/Resources/PackageManager/threshold_packages.py')

        self.assertEqual(package_backend.backend_script(), legacy)

    def test_explicit_helper_keeps_precedence(self):
        explicit = self.add_backend(self.home / 'custom/threshold_packages.py')
        self.add_backend(self.home / 'Library/Application Support/Threshold XR/Tools/PackageManager/threshold_packages.py')
        os.environ['THRESHOLD_PACKAGE_MANAGER'] = str(explicit)

        self.assertEqual(package_backend.backend_script(), explicit)

    def test_invalid_explicit_helper_does_not_fall_back(self):
        self.add_backend(self.home / 'Library/Application Support/Threshold XR/Tools/PackageManager/threshold_packages.py')
        os.environ['THRESHOLD_PACKAGE_MANAGER'] = str(self.home / 'missing/threshold_packages.py')

        with self.assertRaisesRegex(ValueError, 'package backend is unavailable'):
            package_backend.backend_script()


if __name__ == '__main__':
    unittest.main()
