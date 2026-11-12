#!/usr/bin/env python3
"""Export reviewed source changes from a dedicated OpenXpon worktree."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path)
args = parser.parse_args()
source = args.source.resolve()
lock = json.loads((ROOT / 'upstream.lock.json').read_text())

def git(*args):
    return subprocess.check_output(['git', '-C', str(source)] + list(args))

if git('rev-parse', 'HEAD').decode().strip() != lock['commit']:
    parser.error('source HEAD must be the pinned upstream revision with changes uncommitted')
paths = set(git('diff', '--name-only', '-z', lock['commit']).decode().split('\0'))
paths.update(git('ls-files', '--others', '--exclude-standard', '-z', '--',
                 'configs', 'package', 'target', 'tools/tenda-hg1').decode().split('\0'))
paths.discard('')
files, removed = [], []
overlay = ROOT / 'overlay'
# Replace only the generated overlay, never anything in the source worktree.
if overlay.exists():
    shutil.rmtree(overlay)
for name in sorted(paths):
    rel = Path(name)
    if rel.is_absolute() or '..' in rel.parts:
        raise ValueError('invalid source path: ' + name)
    if rel.suffix == '.pyc' or '__pycache__' in rel.parts:
        continue
    p = source / rel
    if p.is_symlink():
        raise ValueError('review symlink explicitly before export: ' + name)
    if not p.exists():
        removed.append(name)
        continue
    if not p.is_file():
        raise ValueError('not a regular file: ' + name)
    content = p.read_bytes()
    if len(content) > 8 * 1024 * 1024:
        raise ValueError('unexpected source size: ' + name)
    mode = 0o755 if p.stat().st_mode & 0o111 else 0o644
    target = overlay / rel
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(content)
    target.chmod(mode)
    files.append({'path': name, 'bytes': len(content), 'sha256': hashlib.sha256(content).hexdigest(),
                  'mode': mode})
manifest = {'schema': 1, 'upstream_commit': lock['commit'], 'files': files, 'removed': removed}
(ROOT / 'source-manifest.json').write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n')
print(json.dumps({'files': len(files), 'removed': len(removed), 'bytes': sum(x['bytes'] for x in files)}))
