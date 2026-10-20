#!/usr/bin/env python3
# Copyright 2026, Nick Kennedy
# SPDX-License-Identifier: BSL-1.0
"""Audit DT_NEEDED across all prepared ELF inputs; this does not execute them.
Uses Klepton's explicit shim list as the source for expected missing files.
Relocation/constructor tests are still needed to establish import compatibility.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--libs',type=Path,required=True)
parser.add_argument('--klepton',type=Path,required=True)
parser.add_argument('--output',type=Path,required=True,help='New JSON file')
args=parser.parse_args()
manifest=args.libs/'libraries.json'
entries=json.loads(manifest.read_text())
source=(args.klepton/'runtime/kl_dl.c').read_text()
match=re.search(r'static int kl_dep_is_shim_served\([^)]*\)\s*\{\s*static const char \*shim\[\]\s*=\s*\{(.*?)\};',source,re.S)
assert match,'Klepton shim-list format changed; update the parser explicitly'
body=re.sub(r'//[^\n]*|/\*.*?\*/','',match[1],flags=re.S)
shim=set(re.findall(r'"([^"]+)"',body))
missing={};served={};needed={}
for path in sorted(set(entries.values())):
    text=subprocess.check_output(['/opt/homebrew/opt/llvm/bin/llvm-readelf','-d',path],text=True)
    names=re.findall(r'\(NEEDED\).*?\[(.*?)\]',text)
    needed[path]=names
    for name in names:
        if name not in entries:
            (served if name in shim else missing).setdefault(name,[]).append(path)
result={'library_manifest_sha256':hashlib.sha256(manifest.read_bytes()).hexdigest(),
        'library_names':len(entries),'unique_elf_files':len(needed),
        'missing':missing,'shim_served_missing_files':served,'needed':needed,
        'scope':'Static packaging audit only; no ELF code, constructors or entry points executed.'}
with args.output.open('x') as output:json.dump(result,output,indent=2);output.write('\n')
print('ELF files:',len(needed),'library names:',len(entries),'missing non-shim dependencies:',len(missing))
for name in sorted(missing):print('missing:',name)
raise SystemExit(bool(missing))
