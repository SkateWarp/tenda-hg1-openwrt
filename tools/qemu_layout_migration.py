#!/usr/bin/env python3
"""Exercise a configuration-preserving v2-to-v3 migration in the Malta lab."""

import argparse
import functools
import http.server
import json
from pathlib import Path
import re
import sys
import tarfile
import threading

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'overlay/tools/tenda-hg1'))

from flash_layout import OVERLAY, OVERLAY_SIZE, ROOT, START
from prepare_migration import prepare
from qemu_control import VM, inputs, record, save

MODULE = 'kmod-hg1-gpon'


def feed(directory, rootfs):
    manifest = json.loads((directory/'package-feed.json').read_text())
    if manifest['status'] != 'PASS' or manifest['rootfs']['sha256'] != record(rootfs)['sha256']:
        raise ValueError('The signed APK feed does not match the rootfs')
    packages = {}
    for name, version in manifest['optional_packages'].items():
        path = directory / f'{name}-{version}.apk'
        if record(path) != manifest['files'][path.name]:
            raise ValueError(f'Wrong payload for {name}')
        packages[name] = (version, path)
    return packages


def check_versions(vm, packages):
    manifest = vm.run('apk --network=no list --installed --manifest').splitlines()
    for name, (version, _) in packages.items():
        if f'{name} {version}' not in manifest:
            raise RuntimeError(f'Wrong installed version for {name}')


def boot_overlay(vm):
    vm.boot()
    ready = "grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null"
    vm.run(f'for i in $(seq 1 110); do {ready} && break; sleep 1; done; {ready}', timeout=145)


def install_fixture(vm, family):
    vm.run('mkdir /tmp/pkgs && wget -T 25 http://192.168.1.4/packages.tar -O /tmp/pkgs.tar && '
           'tar -xf /tmp/pkgs.tar -C /tmp/pkgs && rm /tmp/pkgs.tar', timeout=60)
    vm.run(f'apk verify /tmp/pkgs/{family}/*.apk && '
           f'apk --wait 45 --network=no --no-scripts add /tmp/pkgs/{family}/*.apk && sync', timeout=160)


def capture_file(vm, path):
    content = vm.run(f"""hexdump -v -e '1/1 "%02x"' {path}""", timeout=65)
    captures = re.findall(r'(?m)^([0-9a-f]{2,})\r?$', content)
    if len(captures) != 1:
        raise RuntimeError('The console capture did not contain one complete file')
    return bytes.fromhex(captures[0])


def backup_from_v2(vm, packages, output):
    boot_overlay(vm)
    install_fixture(vm, 'old')
    check_versions(vm, packages)
    vm.run("uci set system.@system[0].hostname=hglayout-test && uci commit system && "
           "uci set network.wan.proto=pppoe_half && uci set network.wan.username=synthetic-layout && "
           "uci set network.wan.half_bridge_mac=02:24:60:00:00:01 && uci commit network && "
           "uci set gpon.optical=optical && uci set gpon.optical.enabled=0 && uci commit gpon")
    vm.run('umask 077; sysupgrade -b /tmp/v2-config.tgz >/dev/null 2>&1', timeout=60)
    backup = output/'v2-config.tgz'
    backup.write_bytes(capture_file(vm, '/tmp/v2-config.tgz'))
    world = output/'v2-optional-world'
    vm.run("awk 'FILENAME == ARGV[1] { base[$0]; next } NF && !($0 in base)' "
           '/rom/etc/apk/world /etc/apk/world > /tmp/v2-optional-world')
    world.write_bytes(capture_file(vm, '/tmp/v2-optional-world'))
    vm.reboot_to_exit()
    return backup, world


def exercise_restore(vm):
    boot_overlay(vm)
    vm.run('wget -T 25 http://192.168.1.4/kernel.bin -O /tmp/target-kernel.bin', timeout=60)
    vm.run("printf '/dev/vdc,4096,hg1_layout_test\n' > /sys/module/block2mtd/parameters/block2mtd && "
           "grep -q '^mtd1: 001a0000 00001000 \"hg1_layout_test\"' /proc/mtd && "
           'mkdir /tmp/v3 && mount -t jffs2 -o noatime /dev/mtdblock1 /tmp/v3')
    restore = '. /lib/upgrade/hg1.sh && . /lib/upgrade/hg1-config.sh && '
    journal = '/tmp/v3/.hg1-config'
    vm.run(restore + f'hg1_config_restore_at /tmp/v3 /dev/vda /dev/vda && test -s {journal}/ready')
    vm.run(restore + f'cp {journal}/config.tgz /tmp/saved.tgz && '
           f'printf x >> {journal}/config.tgz && '
           '! hg1_config_restore_at /tmp/v3 /tmp/target-kernel.bin /dev/vda && '
           f'test -s {journal}/ready && test ! -e /tmp/v3/upper && mv /tmp/saved.tgz {journal}/config.tgz')
    vm.run(restore + 'hg1_config_restore_at /tmp/v3 /tmp/target-kernel.bin /dev/vda && '
           f'test ! -e {journal} && test -s /tmp/v3/upper/etc/config/network && '
           'test "$(readlink /tmp/v3/.fs_state)" = 2 && '
           'test -s /tmp/v3/upper/etc/backup/apk-world.before-upgrade && umount /tmp/v3 && sync')
    vm.reboot_to_exit()


def check_settings(vm, world):
    vm.run('test "$(uci get system.@system[0].hostname)" = hglayout-test && '
           'test "$(uci get network.wan.proto)" = pppoe_half && '
           'test "$(uci get network.wan.username)" = synthetic-layout && '
           'test "$(uci get network.wan.half_bridge_mac)" = 02:24:60:00:00:01 && '
           'test "$(uci get gpon.optical.enabled)" = 0 && '
           'test "$(readlink /overlay/.fs_state)" = 2 && '
           'test ! -e /overlay/.hg1-config && test "$(cat /sys/class/mtd/mtd0/size)" = 1703936')
    digest = record(world)['sha256']
    if digest not in vm.run('sha256sum /etc/backup/apk-world.before-upgrade'):
        raise RuntimeError('The package request list differs from the saved copy')


def free_overlay(vm):
    line = vm.run("df -k /overlay | awk '$NF == \"/overlay\" {print $2,$4}'")
    values = re.findall(r'(?m)^(\d+)[ \t]+(\d+)\r?$', line)
    if len(values) != 1:
        raise RuntimeError('Could not read the mounted overlay capacity')
    total, free = map(int, values[0])
    if total * 1024 != OVERLAY_SIZE:
        raise RuntimeError('The mounted overlay has the wrong capacity')
    return free


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel', 'legacy-rootfs', 'legacy-feed', 'candidate',
                 'feed', 'older-module', 'mkfs', 'output'):
        parser.add_argument('--'+name, required=True, type=Path)
    parser.add_argument('--legacy-fixture', type=Path,
                        help='Reuse a configuration and package list saved by an earlier v2 lab session')
    args = parser.parse_args()
    output = args.output.resolve()
    source = args.candidate/'unsigned-rootfs.bin'
    old = feed(args.legacy_feed, args.legacy_rootfs)
    new = feed(args.feed, source)
    if set(old) != set(new):
        raise ValueError('The optional package sets differ')
    old_version = re.fullmatch(r'kmod-hg1-gpon-(.+)\.apk', args.older_module.name)
    if not old_version:
        raise ValueError('Supply an older signed kmod-hg1-gpon APK')
    old[MODULE] = (old_version[1], args.older_module)
    updates = {name: item for name, item in new.items() if old[name][0] != item[0]}
    if MODULE not in updates:
        raise ValueError('The fixture must exercise a new optical module version')

    output.mkdir(mode=0o700, parents=True, exist_ok=False)
    files = output/'transfer'
    files.mkdir()
    with tarfile.open(files/'packages.tar', 'w') as archive:
        for family, packages in (('old', old), ('new', updates)):
            for _, path in packages.values():
                archive.add(path, arcname=f'{family}/{path.name}')
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(files))
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    network = ['-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
               f'guestfwd=tcp:192.168.1.4:80-tcp:127.0.0.1:{server.server_port}',
               '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=']
    vm = None
    report = {'status': 'RUNNING', 'checks': [],
              'scope': 'Physical layout is checked against the compiled DTB. Malta runs actual '
                       'HG1 userspace and JFFS2 on private 4 KiB file-backed MTD. The restore is '
                       'invoked on a separate MTD before booting its overlay. Package scripts '
                       'are disabled because this kernel does not emulate the optical ASIC.'}
    try:
        if args.legacy_fixture:
            backup = args.legacy_fixture/'v2-config.tgz'
            world = args.legacy_fixture/'v2-optional-world'
        else:
            rootfs, overlay, _ = inputs(args.kernel, output/'legacy', args.legacy_rootfs)
            vm = VM(args.kernel, rootfs, output/'legacy-boot', overlay, network=network)
            backup, world = backup_from_v2(vm, old, output)
            vm.close()
            vm = None
        requests = [re.split(r'[<>=~@]', line, maxsplit=1)[0] for line in world.read_text().splitlines()]
        if not all(name in requests for name in old):
            raise RuntimeError('The legacy package request list is incomplete')
        report['legacy_fixture'] = {'reused': args.legacy_fixture is not None,
                                    'backup': record(backup), 'world': record(world)}
        report['checks'].append('The v2 fixture has a sysupgrade configuration backup and its package request list')

        image = output/'private-migration-fixture.bin'
        report['image'] = prepare(args.candidate, backup, world, image, args.mkfs)
        kernel = (args.candidate/'unsigned-kernel.bin').read_bytes()
        root = source.read_bytes()
        payload = image.read_bytes()
        offset = OVERLAY - START
        if payload[:len(kernel)] != kernel:
            raise RuntimeError('The private image changed the kernel')
        if payload[ROOT-START:ROOT-START+len(root)] != root:
            raise RuntimeError('The private image changed the SquashFS')
        rootfs, blank, evidence = inputs(args.kernel, output/'target', source, OVERLAY_SIZE)
        report['rootfs'] = evidence['rootfs']
        migrated = output/'migrated-overlay.bin'
        migrated.write_bytes(payload[offset:])
        (files/'kernel.bin').write_bytes(kernel)
        drives = ['-drive', f'file={migrated},if=none,format=raw,id=journal',
                  '-device', 'virtio-blk-pci,drive=journal']
        vm = VM(args.kernel, rootfs, output/'restore', blank, network=network+drives)
        exercise_restore(vm)
        vm.close()
        vm = None
        report['checks'].append('The restore journal rejects corrupt data, ignores an unmatched payload and commits once')

        vm = VM(args.kernel, rootfs, output/'v3-boot', migrated, network=network)
        boot_overlay(vm)
        check_settings(vm, world)
        install_fixture(vm, 'old')
        check_versions(vm, old)
        report['before_package_upgrade_kib'] = free_overlay(vm)
        vm.run('apk verify /tmp/pkgs/new/*.apk && '
               'apk --wait 45 --network=no --no-scripts add /tmp/pkgs/new/*.apk && sync', timeout=170)
        check_versions(vm, new)
        report['after_package_upgrade_kib'] = free_overlay(vm)
        vm.reboot_to_exit()
        vm.close()
        vm = None

        vm = VM(args.kernel, rootfs, output/'v3-reboot', migrated, network=network)
        boot_overlay(vm)
        check_settings(vm, world)
        check_versions(vm, new)
        report['checks'].append('v3 retains the saved WAN and optical settings and all updated packages after reboot')
        report['updated_packages'] = {name: [old[name][0], new[name][0]] for name in updates}
        report['status'] = 'PASS'
    except BaseException as error:
        report['status'] = 'FAIL'
        report['error'] = str(error)
        raise
    finally:
        if vm is not None:
            vm.close()
        server.shutdown()
        server.server_close()
        save(output/'qemu-layout-migration.json', report)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
