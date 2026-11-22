#!/usr/bin/env python3
"""Export HG1 packages, additive files and explicit patches against pinned upstream."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parent
PACKAGES = {
    'package/utils/gpon-emergency-state': 'gpon-emergency-state',
    'package/utils/luci-app-hg1': 'luci-app-hg1',
    'package/utils/omci-mib': 'omci-mib',
    'package/utils/tenda-hg1-port-policy': 'tenda-hg1-port-policy',
    'package/utils/tenda-hg1-gateway-services': 'tenda-hg1-gateway-services',
    'package/utils/tenda-hg1-sip-proxy': 'tenda-hg1-sip-proxy',
    'package/utils/tenda-hg1-factory-reset': 'tenda-hg1-factory-reset',
    'package/network/services/ont-mongoose': 'ont-mongoose',
}
OPTICS_PACKAGE = 'package/utils/gpon-provision/src'
OPTICS_KERNEL = 'target/linux/realtek-luna/files-*/drivers/net/ethernet/realtek/hg1'
SHARED_OPTICS_FILES = (
    'hg1_optics.h', 'hg1_optics_backend.h', 'hg1_optics_backend_compat.h',
    'hg1_optics_io.c', 'hg1_optics_sequence.c', 'hg1_optics_sequence.h',
)


def group(name):
    if name.startswith(('target/linux/generic/', 'config/')):
        return '010-kernel-6.18.63-compatibility'
    if name.startswith(('target/linux/gpon-common/',)) or '/drivers/net/' in name:
        return '030-gpon-and-network-drivers'
    if name.startswith('target/'):
        return '020-hg1-platform-and-storage'
    return '040-openwrt-package-integration'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    source = parser.parse_args().source.resolve()
    lock = json.loads((ROOT / 'upstream.lock.json').read_text())

    def git(*args):
        return subprocess.check_output(['git', '-C', str(source), *args])

    if git('rev-parse', 'HEAD').decode().strip() != lock['commit']:
        parser.error('source HEAD must be pinned upstream with changes uncommitted')
    changed = set(git('diff', '--name-only', '-z', lock['commit']).decode().split('\0')) - {''}
    added = set(git('ls-files', '--others', '--exclude-standard', '-z', '--',
                    'configs', 'package', 'target', 'tools/tenda-hg1').decode().split('\0')) - {''}

    # The kernel and APK both compile the sequencer at their normal source paths.
    # Store their shared sources once in the port and verify any prepared copies
    # before replacing the previous export.
    shared = {}
    for name in sorted(added):
        path = Path(name)
        if path.name not in SHARED_OPTICS_FILES or not path.parent.match(OPTICS_KERNEL):
            continue
        canonical = f'{OPTICS_PACKAGE}/{path.name}'
        if canonical not in added:
            continue
        kernel_file = source / path
        package_file = source / canonical
        for file in (kernel_file, package_file):
            if file.is_symlink() or not file.is_file():
                raise ValueError('unexpected shared optical source: ' + str(file))
        if kernel_file.read_bytes() != package_file.read_bytes():
            raise ValueError(f'shared optical sources differ: {name} and {canonical}')
        if (kernel_file.stat().st_mode ^ package_file.stat().st_mode) & 0o111:
            raise ValueError(f'shared optical source modes differ: {name} and {canonical}')
        shared[name] = canonical

    files, removed, patches = [], [], []
    # Only these generated directories are replaced, never the source worktree.
    for directory in ('overlay', 'packages', 'patches'):
        path = ROOT / directory
        if path.exists():
            shutil.rmtree(path)
        path.mkdir()
    for key in sorted({group(name) for name in changed}):
        names = sorted(name for name in changed if group(name) == key)
        data = git('diff', '--binary', '--full-index', lock['commit'], '--', *names)
        name = 'patches/' + key + '.patch'
        (ROOT / name).write_bytes(data)
        patches.append({'path': name, 'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest(),
                        'targets': names})
    for name in sorted(changed | added):
        rel = Path(name)
        if rel.is_absolute() or '..' in rel.parts:
            raise ValueError('invalid source path: ' + name)
        if rel.suffix == '.pyc' or '__pycache__' in rel.parts:
            continue
        path = source / rel
        if path.is_symlink():
            raise ValueError('review source symlink before export: ' + name)
        if not path.exists():
            removed.append(name)
            continue
        if not path.is_file() or path.stat().st_size > 8 * 1024 * 1024:
            raise ValueError('unexpected source file: ' + name)
        data = path.read_bytes()
        mode = 0o755 if path.stat().st_mode & 0o111 else 0o644
        entry = {'path': name, 'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest(), 'mode': mode}
        if name in changed:
            entry['patch'] = 'patches/' + group(name) + '.patch'
        else:
            source_name = shared.get(name, name)
            storage = 'overlay/' + source_name
            for prefix, package in PACKAGES.items():
                if source_name.startswith(prefix + '/'):
                    storage = 'packages/' + package + source_name[len(prefix):]
                    break
            if source_name == name:
                target = ROOT / storage
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
                target.chmod(mode)
            entry['source'] = storage
        files.append(entry)
    manifest = {'schema': 2, 'upstream_commit': lock['commit'], 'files': files,
                'removed': removed, 'patches': patches, 'package_paths': PACKAGES}
    (ROOT / 'source-manifest.json').write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n')
    print(json.dumps({'files': len(files), 'removed': len(removed), 'patches': len(patches),
                      'package_recipes': len(PACKAGES), 'modified_upstream_files': len(changed)}))


if __name__ == '__main__':
    main()
