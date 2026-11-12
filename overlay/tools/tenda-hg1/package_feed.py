#!/usr/bin/env python3
"""Bundle the exact signed APKs installed in a successful HG1 build."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def record(path):
    return {'bytes': path.stat().st_size, 'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('destination', type=Path)
    dest = parser.parse_args().destination.resolve()
    if dest.exists():
        parser.error('use a new output directory')
    manifest = json.loads((ROOT/'artifacts/hg1/build-manifest.json').read_text())
    if manifest.get('status') != 'PASS':
        raise ValueError('a completed passing firmware build is required')
    from build import source_records
    if source_records() != manifest['sources']:
        raise ValueError('sources changed since the recorded firmware build')
    rootfs = record(ROOT/'artifacts/hg1/unsigned-rootfs.bin')
    if any(rootfs[k] != manifest['artifacts']['rootfs'][k] for k in rootfs):
        raise ValueError('rootfs no longer matches the recorded firmware build')
    package_list = ROOT/'bin/targets/realtek-luna/taroko/openwrt-realtek-luna-taroko.manifest'
    selected = []
    for line in package_list.read_text().splitlines():
        name, version = line.split(' - ', 1)
        filename = name + '-' + version + '.apk'
        matches = list((ROOT/'bin').rglob(filename))
        if len(matches) != 1:
            raise ValueError('expected one matching package: ' + filename)
        selected.append(matches[0])
    dest.mkdir(parents=True)
    (dest/'keys').mkdir()
    public_key = ROOT/'public-key.pem'
    shutil.copyfile(public_key, dest/'keys/public-key.pem')
    for source in selected:
        shutil.copyfile(source, dest/source.name)
    apk = str(ROOT/'staging_dir/host/bin/apk')
    files = [str(dest/p.name) for p in selected]
    subprocess.run([apk, '--keys-dir', str(dest/'keys'), 'verify', *files], check=True)
    subprocess.run([apk, '--keys-dir', str(dest/'keys'), 'mkndx', '--sign-key', str(ROOT/'private-key.pem'),
                    '--description', 'HG1 pinned OpenXpon 17e9e834 / Linux 6.18.63',
                    '--output', str(dest/'packages.adb'), *files], check=True)
    subprocess.run([apk, '--keys-dir', str(dest/'keys'), 'verify', str(dest/'packages.adb')], check=True)
    report = {'status': 'PASS', 'build_id': manifest['build_id'], 'rootfs': manifest['artifacts']['rootfs'],
              'upstream_commit': manifest['upstream_commit'], 'package_count': len(selected),
              'scope': 'Signed packages matching this HG1 image, not a general upstream OpenWrt repository. Kernel packages require the exact installed kernel ABI.',
              'tool': record(Path(__file__)), 'public_key': record(public_key),
              'files': {p.relative_to(dest).as_posix(): record(p) for p in dest.rglob('*') if p.is_file()}}
    (dest/'package-feed.json').write_text(json.dumps(report, indent=2, sort_keys=True)+'\n')
    print(json.dumps({'status': 'PASS', 'packages': len(selected), 'destination': str(dest)}))


if __name__ == '__main__':
    main()
