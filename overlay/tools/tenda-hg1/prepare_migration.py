#!/usr/bin/env python3
"""Build a private v3 migration image from a checked HG1 build and a config backup."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import zlib

from check_board_kernel import PREINIT, inspect as inspect_board, parse_config, parse_dtb
from check_image import inspect
from flash_layout import END, ERASE_SIZE, LAYOUT, OVERLAY, OVERLAY_SIZE, START
from package_image import factory_image, package

UPGRADE = PREINIT.parent.parent / 'upgrade'
HOST_MKFS = Path(__file__).resolve().parents[2] / 'staging_dir/host/bin/mkfs.jffs2'


def prepare(candidate, backup, world, destination, mkfs=None):
    kernel = candidate / 'unsigned-kernel.bin'
    rootfs = candidate / 'unsigned-rootfs.bin'
    dtb = candidate / 'board.dtb'
    config = candidate / 'kernel.config'
    for path in (kernel, rootfs, dtb, config, backup, *([world] if world else [])):
        if not path.is_file() or Path('/dev') in path.resolve().parents:
            raise ValueError(f'Expected a regular file: {path}')
    manifest = json.loads((candidate/'build-manifest.json').read_text())
    if (manifest['status'] != 'PASS' or manifest['firmware_layout'] != LAYOUT
            or not all(manifest['checks'].values())):
        raise ValueError('The candidate must be a checked v3 build')
    for name, path in (('kernel', kernel), ('rootfs', rootfs), ('dtb', dtb), ('kernel_config', config)):
        expected = manifest['artifacts'][name]
        data = path.read_bytes()
        if len(data) != expected['bytes'] or hashlib.sha256(data).hexdigest() != expected['sha256']:
            raise ValueError(f'Candidate {name} differs from the build manifest')
    if inspect(kernel, rootfs, dtb)['status'] != 'PASS':
        raise ValueError('The firmware payload or appended device tree failed validation')
    settings = parse_config(config.read_bytes())
    board = inspect_board(parse_dtb(dtb.read_bytes()), settings, PREINIT.read_text(),
                          settings.get('LUNA_GPON') == 'm')
    if not board['pass']:
        raise ValueError('The kernel device tree and configuration must match the v3 board')
    busybox = shutil.which('busybox')
    if mkfs is None:
        mkfs = str(HOST_MKFS) if HOST_MKFS.is_file() else shutil.which('mkfs.jffs2')
    if not busybox or not mkfs:
        raise ValueError('BusyBox and a 4 KiB-capable mkfs.jffs2 are required')

    with tempfile.TemporaryDirectory(prefix='hg1-migration-', dir=destination.parent) as directory:
        work = Path(directory)
        volume = work / 'volume'
        volume.mkdir()
        applets = work / 'applets'
        applets.mkdir()
        for name in ('tar', 'awk', 'gzip'):
            (applets / name).symlink_to(busybox)
        empty = work / 'empty-world'
        empty.touch()
        capsule = work / 'image.tar'
        package(kernel, rootfs, capsule)
        subprocess.run(['/bin/sh', '-ec',
                        '''. "$1/hg1.sh"
                           . "$1/hg1-config.sh"
                           HG1_ROM_APK_WORLD="$2"
                           HG1_APK_WORLD="$3"
                           hg1_config_stage_at "$4" "$5" "$6"''',
                        'hg1-migration', str(UPGRADE), str(empty), str(world or empty),
                        str(volume), str(capsule), str(backup)],
                       env=dict(os.environ, PATH=f'{applets}:{os.environ["PATH"]}'),
                       check=True)

        # Estimate the peak inode/data footprint while the journal and restored
        # upper coexist. Use uncompressed nodes so the estimate does not require
        # the kernel to achieve a particular compression ratio.
        probe = volume / 'upper'
        probe.mkdir()
        subprocess.run([busybox, 'tar', '-xzf', str(volume/'.hg1-config/config.tgz'),
                        '-C', str(probe)], check=True)
        data_file = work / 'overlay.jffs2'
        mkfs_cmd = [str(mkfs), '--big-endian', '--squash-uids', '--eraseblock', str(ERASE_SIZE),
                    '--pagesize', str(ERASE_SIZE // 2), '--compression-mode=none',
                    '--root', str(volume), '--output', str(data_file)]
        subprocess.run(mkfs_cmd, check=True)
        peak = data_file.stat().st_size
        # fs/jffs2/build.c reserves two blocks, 2% of the medium and 100
        # bytes per block. Include the package reset reserve and two log blocks.
        overhead = OVERLAY_SIZE // 50 + 100 * (OVERLAY_SIZE // ERASE_SIZE)
        reserved = ERASE_SIZE * (4 + (overhead + ERASE_SIZE - 1) // ERASE_SIZE) + 32768
        if peak + reserved > OVERLAY_SIZE:
            raise ValueError('Restoring this backup would leave too little space for JFFS2 writes')
        shutil.rmtree(probe)
        subprocess.run(mkfs_cmd + [f'--pad={OVERLAY_SIZE}'], check=True)
        overlay = data_file.read_bytes()
        if len(overlay) != OVERLAY_SIZE or any(
                overlay[i:i+4] != b'\x19\x85\x20\x03'
                for i in range(0, OVERLAY_SIZE, ERASE_SIZE)):
            raise ValueError('JFFS2 eraseblock markers differ from the HG1 geometry. '
                             'Use the OpenWrt host mkfs.jffs2.')

        raw = work / 'migration.bin'
        factory_image(kernel, rootfs, raw)
        image = bytearray(raw.read_bytes())
        image[OVERLAY-START:] = overlay
        if len(image) != END - START:
            raise ValueError('Unexpected migration image length')
        fd = os.open(destination, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        try:
            with os.fdopen(fd, 'wb') as stream:
                stream.write(image)
                stream.flush()
                os.fsync(stream.fileno())
        except OSError:
            destination.unlink(missing_ok=True)
            raise

    return {'layout': LAYOUT, 'flash_offset': hex(START), 'bytes': len(image),
            'sha256': hashlib.sha256(image).hexdigest(), 'crc32': f'{zlib.crc32(image):08x}',
            'overlay_bytes': OVERLAY_SIZE, 'estimated_restore_bytes': peak,
            'saved_package_requests': world is not None}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate', required=True, type=Path, help='Verified v3 build directory')
    parser.add_argument('--backup', required=True, type=Path, help='Same-unit sysupgrade configuration backup')
    parser.add_argument('--world', type=Path, help='Optional package requests from the same unit')
    parser.add_argument('--mkfs', type=Path, help='OpenWrt host mkfs.jffs2 with 4 KiB eraseblock support')
    parser.add_argument('--output', required=True, type=Path, help='New private migration image file')
    args = parser.parse_args()
    try:
        report = prepare(*(getattr(args, name).resolve() if getattr(args, name) else None
                           for name in ('candidate', 'backup', 'world', 'output', 'mkfs')))
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{error}\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
