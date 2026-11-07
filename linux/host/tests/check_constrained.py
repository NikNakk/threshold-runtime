#!/usr/bin/env python3
# SPDX-License-Identifier: BSL-1.0
# Copyright 2026, Nick Kennedy
"""Only launches host preflight; all guest paths deliberately nonexistent."""
import pathlib
import subprocess
import sys

host = pathlib.Path(sys.argv[1]).resolve()
check = subprocess.run([str(host), '--constrained-check'], capture_output=True, text=True)
assert check.returncode == 0 and 'guest execution disabled' in check.stdout, check
for args in (
    ['--libdir', '/nonexistent-alyx', '--probe', 'libvscript.so'],
    ['--libdir', '/nonexistent-alyx', '--game', '/nonexistent-alyx'],
    ['--constrained-check', '--probe', 'libvscript.so'],
):
    result = subprocess.run([str(host), *args], capture_output=True, text=True)
    assert result.returncode == 2, result
    assert 'Source2Main' not in result.stderr and 'loaded with dependencies' not in result.stdout
enabled = subprocess.run([str(host), '--run-constrained', '--libdir', '/nonexistent-alyx', '--probe', 'missing.so'], capture_output=True, text=True)
assert enabled.returncode == 1 and 'FAILED:' in enabled.stdout, enabled
symbols = subprocess.check_output(['nm', str(host)], text=True)
for symbol in ('_kl_luafix_install', '_kl_guestfix_install'):
    assert symbol not in symbols, symbol
assert '_kl_lua_builtin_install' in symbols
print('PASS: constrained default rejection, explicit missing-file probe and excluded patch symbols')
