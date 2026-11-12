#!/usr/bin/env python3
"""Check reconstructed sources against their manifest and a recorded build."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('prepared_tree', type=Path)
parser.add_argument('--build-manifest', type=Path, default=ROOT/'reports/build-manifest.json')
args = parser.parse_args()
tree = args.prepared_tree.resolve()
overlay = json.loads((ROOT/'source-manifest.json').read_text())
build = json.loads(args.build_manifest.read_text())
head = subprocess.check_output(['git', '-C', str(tree), 'rev-parse', 'HEAD'], text=True).strip()
if head != overlay['upstream_commit']:
    raise ValueError('Prepared tree is not at the pinned upstream commit')
for item in overlay['files']:
    path = tree/item['path']
    if path.is_symlink() or path.stat().st_mode & 0o777 != item['mode']:
        raise ValueError('Overlay file type or mode mismatch: '+item['path'])
    data = path.read_bytes()
    if len(data) != item['bytes'] or hashlib.sha256(data).hexdigest() != item['sha256']:
        raise ValueError('Overlay bytes differ: '+item['path'])
for name in overlay['removed']:
    if (tree/name).exists():
        raise ValueError('Removed upstream file still exists: '+name)
sys.path.insert(0, str(tree/'tools/tenda-hg1'))
spec = importlib.util.spec_from_file_location('hg1_prepared_build', tree/'tools/tenda-hg1/build.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
expected = {item['path']: item for item in build['sources']}
actual = {item['path']: item for item in module.source_records()}
if actual != expected:
    changed = sorted(k for k in set(actual) | set(expected) if actual.get(k) != expected.get(k))
    raise ValueError('Recorded build sources differ (%d inputs; first 12): %s' %
                     (len(changed), ', '.join(changed[:12])))
print(json.dumps({'status': 'PASS', 'source_files': len(overlay['files']),
                  'patches': len(overlay.get('patches', [])),
                  'standalone_packages': len(overlay.get('package_paths', {})),
                  'removed_files': len(overlay['removed']), 'build_source_records': len(actual),
                  'scope': 'Pinned upstream plus explicit patches, additive files, standalone packages and pinned feeds; file modes, links and all recorded source hashes checked. This is not a second binary build.'}, indent=2))
