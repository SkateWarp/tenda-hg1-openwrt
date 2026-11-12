#!/usr/bin/env python3
"""Prepare the exact LuCI revision without modifying an existing checkout."""
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def source_paths():
    """Hash the tracked inputs of installed feed packages, including luci.mk."""
    lock = json.loads(Path(__file__).with_name('luci-feed.lock.json').read_text())
    paths = []
    for name, revision in (('packages', lock['packages']), ('luci', lock)):
        feed = ROOT / 'feeds' / name
        head = subprocess.check_output(['git', '-C', str(feed), 'rev-parse', 'HEAD'], text=True).strip()
        dirty = subprocess.check_output(['git', '-C', str(feed), 'status', '--porcelain', '--untracked-files=no'], text=True)
        if head != revision['commit'] or dirty:
            raise ValueError('Feed revision or tracked content changed: ' + name)
        packages = []
        for link in (ROOT / 'package/feeds' / name).glob('*'):
            resolved = link.resolve()
            if not link.is_symlink() or feed.resolve() not in resolved.parents:
                raise ValueError('Unexpected installed feed package: ' + str(link))
            packages.append(resolved.relative_to(feed.resolve()).as_posix() + '/')
        tracked = subprocess.check_output(['git', '-C', str(feed), 'ls-files', '-z'], text=True).split('\0')
        for path in tracked:
            if path and (any(path.startswith(p) for p in packages) or path in ('luci.mk', 'LICENSE', 'NOTICE')):
                paths.append((feed / path).relative_to(ROOT).as_posix())
    return paths


def prepare():
    lock = json.loads((Path(__file__).with_name('luci-feed.lock.json')).read_text())
    for name, revision in (('packages', lock['packages']), ('luci', lock)):
        feed = ROOT / 'feeds' / name
        if not feed.exists():
            feed.parent.mkdir(exist_ok=True)
            subprocess.run(['git', 'init', str(feed)], check=True)
            subprocess.run(['git', '-C', str(feed), 'remote', 'add', 'origin', revision['repository']], check=True)
            subprocess.run(['git', '-C', str(feed), 'fetch', '--depth=1', 'origin', revision['commit']], check=True)
            subprocess.run(['git', '-C', str(feed), 'checkout', '--detach', 'FETCH_HEAD'], check=True)
        head = subprocess.check_output(['git', '-C', str(feed), 'rev-parse', 'HEAD'], text=True).strip()
        dirty = subprocess.check_output(['git', '-C', str(feed), 'status', '--porcelain', '--untracked-files=no'], text=True)
        if head != revision['commit'] or dirty:
            raise ValueError(name + ' must match the clean pinned revision; existing changes are never overwritten')
        subprocess.run(['./scripts/feeds', 'update', '-i', name], cwd=ROOT, check=True)
    subprocess.run(['./scripts/feeds', 'install', 'cgi-io', 'luasrcdiet'], cwd=ROOT, check=True)
    subprocess.run(['./scripts/feeds', 'install', 'luci-light', 'luci-app-package-manager'], cwd=ROOT, check=True)
    return lock


if __name__ == '__main__':
    print(json.dumps(prepare(), indent=2))
