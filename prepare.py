#!/usr/bin/env python3
"""Recreate pinned upstream, apply explicit patches and install HG1 package sources."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parent


def relative(value):
    path = Path(value)
    if path.is_absolute() or '..' in path.parts or not path.parts:
        raise ValueError('unsafe source path')
    return path


def verify(path, entry):
    if path.is_symlink() or not path.is_file() or path.stat().st_size != entry['bytes']:
        raise ValueError('source type or size mismatch: ' + str(path))
    if hashlib.sha256(path.read_bytes()).hexdigest() != entry['sha256']:
        raise ValueError('source hash mismatch: ' + str(path))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('destination', type=Path)
    dest = parser.parse_args().destination.resolve()
    if dest.exists():
        parser.error('destination must not exist; existing work is never overwritten')
    lock = json.loads((ROOT / 'upstream.lock.json').read_text())
    manifest = json.loads((ROOT / 'source-manifest.json').read_text())
    if manifest.get('schema') != 2 or manifest['upstream_commit'] != lock['commit']:
        raise ValueError('source manifest and upstream lock disagree')
    for patch in manifest['patches']:
        verify(ROOT / relative(patch['path']), patch)
    for entry in manifest['files']:
        relative(entry['path'])
        if entry['mode'] not in (0o644, 0o755):
            raise ValueError('invalid source mode')
        if 'source' in entry:
            verify(ROOT / relative(entry['source']), entry)
    subprocess.run(['git', 'init', str(dest)], check=True)
    subprocess.run(['git', '-C', str(dest), 'remote', 'add', 'origin', lock['repository']], check=True)
    subprocess.run(['git', '-C', str(dest), 'fetch', '--depth=1', 'origin', lock['commit']], check=True)
    subprocess.run(['git', '-C', str(dest), 'checkout', '-b', 'codex/tenda-hg1', 'FETCH_HEAD'], check=True)
    for patch in manifest['patches']:
        command = ['git', '-C', str(dest), 'apply', '--whitespace=nowarn']
        subprocess.run(command + ['--check', str(ROOT / patch['path'])], check=True)
        subprocess.run(command + [str(ROOT / patch['path'])], check=True)
    for entry in manifest['files']:
        target = dest / relative(entry['path'])
        if 'source' in entry:
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / entry['source'], target)
            target.chmod(entry['mode'])
        verify(target, entry)
        if target.stat().st_mode & 0o777 != entry['mode']:
            raise ValueError('prepared source mode differs: ' + entry['path'])
    for name in manifest['removed']:
        if (dest / relative(name)).exists():
            raise ValueError('patch did not remove: ' + name)
    print('Prepared:', dest)
    print('Build: python3 tools/tenda-hg1/build.py build --jobs <number>')


if __name__ == '__main__':
    main()
