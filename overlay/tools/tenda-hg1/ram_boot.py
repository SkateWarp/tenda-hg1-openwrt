#!/usr/bin/env python3
"""Build a separate HG1 kernel with a minimal RAM console and read-only NOR.

This prepares files only. It does not access a device, load an image or write
flash. The production build tree and installable images are left intact.
"""
import argparse
import hashlib
import json
import lzma
import os
from pathlib import Path
import shutil
import struct
import subprocess as sp
import zlib

ROOT = Path(__file__).resolve().parents[2]


def record(path):
    data = path.read_bytes()
    return {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}


def build(directory, jobs):
    directory.mkdir(parents=True, exist_ok=False)
    sources = list((ROOT/'build_dir').glob('target-*/linux-realtek-luna_taroko/linux-6.18.*'))
    chains = list((ROOT/'staging_dir').glob('toolchain-mips_mips32_gcc-*_musl'))
    if len(sources) != 1 or len(chains) != 1:
        raise ValueError('Expected one prepared physical kernel and toolchain')
    source, chain = sources[0], chains[0]
    linux, userspace = directory/'linux', directory/'userspace'
    host = ROOT/'staging_dir/host/bin'
    artifacts = ROOT/'artifacts/hg1'
    firmware = json.loads((artifacts/'build-manifest.json').read_text())
    rootfs = artifacts/'unsigned-rootfs.bin'
    if record(rootfs)['sha256'] != firmware['artifacts']['rootfs']['sha256']:
        raise ValueError('Firmware rootfs differs from its manifest')
    sp.run([str(host/'unsquashfs4'), '-no-progress', '-d', str(userspace), str(rootfs),
            'bin/busybox', 'lib/libc.so', 'lib/libgcc_s.so.1',
            'lib/ld-musl-mips-sf.so.1'], check=True, stdout=sp.DEVNULL)
    init = directory/'init'
    init.write_text('''#!/bin/sh
export PATH=/bin
/bin/busybox mount -t proc proc /proc
/bin/busybox mount -t sysfs sysfs /sys
/bin/busybox mount -t devtmpfs devtmpfs /dev
echo HG1_RAM_CONSOLE_READY
echo 'Minimal RAM console. NOR writes are compiled out. No persistent mounts or optical provisioning.'
/bin/busybox cat /proc/version
/bin/busybox cat /proc/cmdline
/bin/busybox cat /proc/mtd
exec /bin/busybox sh -i
''')
    spec = directory/'initramfs.list'
    rows = ['dir /bin 0755 0 0', 'dir /lib 0755 0 0', 'dir /dev 0755 0 0',
            'dir /proc 0555 0 0', 'dir /sys 0555 0 0', 'dir /tmp 1777 0 0',
            'nod /dev/console 0600 0 0 c 5 1', 'nod /dev/null 0666 0 0 c 1 3',
            'slink /bin/sh busybox 0777 0 0',
            'slink /lib/ld-musl-mips-sf.so.1 libc.so 0777 0 0',
            'file /init %s 0755 0 0' % init]
    for name in ['bin/busybox', 'lib/libc.so', 'lib/libgcc_s.so.1']:
        rows.append('file /%s %s 0755 0 0' % (name, userspace/name))
    spec.write_text('\n'.join(rows)+'\n')
    sp.run(['rsync', '-a', '--exclude=*.o', '--exclude=*.a', '--exclude=*.ko',
            '--exclude=.*.cmd', '--exclude=/vmlinux', '--exclude=/vmlinux.*',
            '--exclude=.git', str(source)+'/', str(linux)+'/'], check=True)
    cross = str(chain/'bin/mips-openwrt-linux-musl-')
    make = ['make', 'ARCH=mips', 'CROSS_COMPILE='+cross]
    env = dict(os.environ, STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl'),
               KBUILD_BUILD_USER='hg1-ram', KBUILD_BUILD_HOST='local',
               KBUILD_BUILD_TIMESTAMP='Fri Nov 13 00:00:00 UTC 2026')
    fragment = directory/'ram.config'
    fragment.write_text('CONFIG_BLK_DEV_INITRD=y\nCONFIG_INITRAMFS_SOURCE="'+str(spec)+'"\n'
                        'CONFIG_INITRAMFS_COMPRESSION_NONE=y\n'
                        'CONFIG_DEVTMPFS=y\nCONFIG_DEVTMPFS_MOUNT=y\n'
                        'CONFIG_BLK_DEV_LOOP=y\nCONFIG_BLK_DEV_LOOP_MIN_COUNT=1\n'
                        '# CONFIG_MTD_LUNA_NOR_WRITE is not set\n')
    with (directory/'configure.log').open('w') as log:
        # This is a new copy. Never clean the production source or build.
        sp.run(make+['mrproper'], cwd=linux, env=env, stdout=log, stderr=sp.STDOUT, check=True)
        shutil.copyfile(artifacts/'kernel.config', linux/'.config')
        sp.run(['scripts/kconfig/merge_config.sh', '-m', '.config', str(fragment)],
               cwd=linux, env=env, stdout=log, stderr=sp.STDOUT, check=True)
        sp.run(make+['olddefconfig'], cwd=linux, env=env, stdout=log, stderr=sp.STDOUT, check=True)
    config = (linux/'.config').read_text().splitlines()
    for required in ['CONFIG_REALTEK_LUNA=y', 'CONFIG_BLK_DEV_INITRD=y',
                     'CONFIG_DEVTMPFS=y', 'CONFIG_BLK_DEV_LOOP=y', 'CONFIG_MTD_LUNA_NOR=y',
                     '# CONFIG_MTD_LUNA_NOR_WRITE is not set',
                     'CONFIG_MIPS_RAW_APPENDED_DTB=y']:
        if required not in config:
            raise ValueError('Required RAM diagnostic configuration missing: '+required)
    with (directory/'build.log').open('w') as log:
        sp.run(make+['-j'+str(jobs), 'vmlinux'], cwd=linux, env=env,
               stdout=log, stderr=sp.STDOUT, check=True)
    raw = directory/'kernel-with-dtb.bin'
    sp.run([cross+'objcopy', '-O', 'binary', '-R', '.note', '-R', '.comment', '-S',
            str(linux/'vmlinux'), str(raw)], check=True)
    kernel_bytes = raw.read_bytes()
    dtb = (artifacts/'board.dtb').read_bytes()
    raw.write_bytes(kernel_bytes+dtb)
    compressed = directory/'kernel-with-dtb.lzma'
    sp.run([str(host/'lzma'), 'e', str(raw), '-lc1', '-lp2', '-pb2', str(compressed)], check=True)
    if lzma.decompress(compressed.read_bytes(), format=lzma.FORMAT_ALONE) != raw.read_bytes():
        raise ValueError('LZMA readback differs')
    image = directory/'hg1-ram-console.uimg'
    sp.run([str(host/'mkimage'), '-A', 'mips', '-O', 'linux', '-T', 'kernel', '-C', 'lzma',
            '-a', '0x80000000', '-e', '0x80000000', '-n', 'HG1 RAM console',
            '-d', str(compressed), str(image)], check=True)
    data = image.read_bytes()
    fields = struct.unpack('>7I4B32s', data[:64])
    if (fields[0] != 0x27051956 or fields[3] != len(data)-64 or
            fields[1] != zlib.crc32(data[:4]+b'\0'*4+data[8:64]) or
            fields[6] != zlib.crc32(data[64:])):
        raise ValueError('Invalid diagnostic uImage')
    symbols = sp.check_output([cross+'nm', '-n', str(linux/'vmlinux')], text=True)
    (directory/'symbols.txt').write_text(symbols)
    elf = sp.check_output([cross+'readelf', '-lW', str(linux/'vmlinux')], text=True)
    (directory/'elf-program-headers.txt').write_text(elf)
    report = {'status': 'BUILT_NOT_BOOTED', 'purpose': 'Minimal physical HG1 RAM console',
              'install_to_flash': False, 'nor_writes_enabled': False,
              'source_build_id': firmware['build_id'], 'firmware_rootfs': record(rootfs),
              'kernel_elf': record(linux/'vmlinux'), 'config': record(linux/'.config'),
              'initramfs_spec': record(spec), 'init': record(init), 'dtb': record(artifacts/'board.dtb'),
              'uimage': record(image), 'decoded_image': record(raw),
              'scope': 'Separate kernel copy; exact current firmware BusyBox and libraries. '
                       'No init services, persistent mounts, optical provisioning or flashing. '
                       'RAM source address and loader workspace must be reviewed before boot.'}
    (directory/'build.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--jobs', type=int, default=8)
    args = parser.parse_args()
    build(args.output.resolve(), args.jobs)
