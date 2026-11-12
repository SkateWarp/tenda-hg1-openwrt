#!/usr/bin/env python3
"""Recreate the pinned source tree and apply this repository's source overlay."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

root=Path(__file__).resolve().parent
parser=argparse.ArgumentParser()
parser.add_argument('destination',type=Path)
args=parser.parse_args()
dest=args.destination.resolve()
if dest.exists():parser.error('destination must not exist; existing work is never overwritten')
lock=json.loads((root/'upstream.lock.json').read_text())
manifest=json.loads((root/'source-manifest.json').read_text())
if manifest.get('upstream_commit') != lock['commit']:
    raise ValueError('overlay and lock disagree on upstream commit')
def relative(value):
    p=Path(value)
    if p.is_absolute() or '..' in p.parts or not p.parts:raise ValueError('unsafe source path')
    return p
for entry in manifest['files']:
    p=root/'overlay'/relative(entry['path'])
    if (p.is_symlink() or p.stat().st_size != entry['bytes']
        or entry['mode'] not in (0o644, 0o755)
        or hashlib.sha256(p.read_bytes()).hexdigest()!=entry['sha256']):
        raise ValueError('source hash mismatch: '+entry['path'])
subprocess.run(['git','init',str(dest)],check=True)
subprocess.run(['git','-C',str(dest),'remote','add','origin',lock['repository']],check=True)
subprocess.run(['git','-C',str(dest),'fetch','--depth=1','origin',lock['commit']],check=True)
subprocess.run(['git','-C',str(dest),'checkout','-b','codex/tenda-hg1','FETCH_HEAD'],check=True)
for name in manifest['removed']:
    (dest/relative(name)).unlink()
for entry in manifest['files']:
    p=relative(entry['path']);target=dest/p
    target.parent.mkdir(parents=True,exist_ok=True)
    shutil.copyfile(root/'overlay'/p,target)
    target.chmod(entry['mode'])
print('Prepared:',dest)
print('Build: python3 tools/tenda-hg1/build.py build --jobs <number>')
