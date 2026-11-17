#!/usr/bin/env python3
"""Exercise the real LuCI package backend on a nearly full JFFS2 overlay."""

import argparse
import functools
import http.server
import json
from pathlib import Path
import re
import tarfile
import threading

from qemu_ethernet_base import VM, inputs, record, save
from qemu_factory_reset import PENDING, RESET_READY

PACKAGES = ('kmod-hg1-gpon', 'pppoe-discovery', 'gpon-provision', 'luci-app-hg1',
            'omci-mib', 'ont-mongoose', 'tenda-hg1-gateway-services')
PAYLOAD = {'tenda-hg1-port-policy': '/usr/sbin/hg1-network',
           'gpon-provision': '/etc/init.d/gpon_provision'}
FILL = '/etc/hg1-space-fixture'
RESERVE_SIZE = 32768
SPACE = "df -k /overlay | awk '$NF == \"/overlay\" {print $4}'"
SHELL = '/usr/libexec/package-manager-call'


def output_line(vm, command, pattern):
    lines = vm.run(command).splitlines()
    matches = [line for line in lines if re.fullmatch(pattern, line)]
    if len(matches) != 1:
        raise RuntimeError(f'Unexpected result for {command}')
    return matches[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel', 'rootfs', 'feed', 'update', 'output'):
        ap.add_argument(f'--{name}', required=True, type=Path)
    ap.add_argument('--package', choices=PAYLOAD, default='tenda-hg1-port-policy')
    ap.add_argument('--reset-update', type=Path,
                    help='Install the signed reset package before filling the overlay')
    ap.add_argument('--free-kib', type=int, default=92)
    behavior = ap.add_mutually_exclusive_group()
    behavior.add_argument('--expect-enospc', action='store_true')
    behavior.add_argument('--interrupt', action='store_true',
                          help='Cut power after the APK pre-commit hook and check recovery')
    args = ap.parse_args()
    if args.interrupt and not args.reset_update:
        ap.error('--interrupt requires the signed reset package')
    filesystem, overlay, report = inputs(args.kernel, args.output, args.rootfs)
    feed = json.loads((args.feed / 'package-feed.json').read_text())
    assert feed['rootfs']['sha256'] == report['rootfs']['sha256']
    name = args.package
    version = re.fullmatch(re.escape(name) + r'-(\d+(?:-r\d+)?)\.apk', args.update.name)
    assert version, f'Select a signed {name} APK for this test'
    version = version[1]
    optional = {name: feed['optional_packages'][name] for name in PACKAGES}
    archive = args.output / 'apks.tar'
    with tarfile.open(archive, 'w') as bundle:
        for package, release in optional.items():
            path = args.feed / f'{package}-{release}.apk'
            assert record(path) == feed['files'][path.name]
            bundle.add(path, arcname=f'base/{path.name}')
        bundle.add(args.update, arcname='update.apk')
        if args.reset_update:
            bundle.add(args.reset_update, arcname='reset.apk')
        if args.interrupt:
            witness = args.output / '99-hg1-space-test'
            witness.write_text(f'#!/bin/sh\n[ "$1" = pre-commit ] || exit 0\n'
                               f'test -f {RESET_READY} && test ! -s {RESET_READY} || exit 1\n'
                               ': > /tmp/apk-pre-commit-ready\nsleep 120\n')
            witness.chmod(0o755)
            bundle.add(witness, arcname=f'hooks/{witness.name}')
    report['update'] = record(args.update)
    report['reset_update'] = record(args.reset_update) if args.reset_update else None
    report['optional_packages'] = optional
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(args.output))
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    network = ['-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
               f'guestfwd=tcp:192.168.1.4:80-tcp:127.0.0.1:{server.server_port}',
               '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=']
    vm = None
    try:
        vm = VM(args.kernel, filesystem, args.output / 'boot', overlay, network=network)
        vm.boot()
        armed = f'test "$(stat -c %s {RESET_READY})" -eq {RESERVE_SIZE}'
        ready = "grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && " + armed
        vm.run(f'for i in $(seq 1 100); do {ready} && break; sleep 1; done; {ready}', timeout=135)
        vm.run('mkdir /tmp/space-test && wget -T 25 http://192.168.1.4/apks.tar -O /tmp/apks.tar && '
               'tar -xf /tmp/apks.tar -C /tmp/space-test && rm /tmp/apks.tar', timeout=40)
        if args.reset_update:
            vm.run('apk --network=no add /tmp/space-test/reset.apk', timeout=125)
        vm.run('apk --network=no --no-scripts add /tmp/space-test/base/*.apk', timeout=125)
        vm.run(f'{armed} && ! {PENDING}')
        if args.interrupt:
            vm.run('mkdir -p /etc/apk/commit_hooks.d && '
                   'mount -o bind /tmp/space-test/hooks /etc/apk/commit_hooks.d')

        def packages():
            lines = vm.run('apk --network=no list --installed --manifest').splitlines()
            return dict(line.split() for line in lines if re.fullmatch(r'[A-Za-z0-9_.+-]+ [^\s]+', line))

        def payload_digest():
            path = PAYLOAD[name]
            return output_line(vm, f'sha256sum {path}', r'[0-9a-f]{64}  ' + re.escape(path)).split()[0]

        starting = packages()
        assert starting[name] != version
        assert all(starting[pkg] == release for pkg, release in optional.items())
        if args.reset_update:
            reset_version = re.fullmatch(r'tenda-hg1-factory-reset-(\d+)\.apk', args.reset_update.name)
            assert reset_version and starting['tenda-hg1-factory-reset'] == reset_version[1]
        before = int(output_line(vm, SPACE, r'\d+'))
        padding = before - args.free_kib
        assert padding >= 0, f'Only {before} KiB before adding the test file'
        if padding:
            vm.run(f'dd if=/dev/urandom of={FILL} bs=1024 count={padding} 2>/dev/null && sync')
        report['free_before_update_kib'] = int(output_line(vm, SPACE, r'\d+'))
        print(f"Free space before update: {report['free_before_update_kib']} KiB", flush=True)
        pad_digest = output_line(vm, f'sha256sum {FILL}', r'[a-f0-9]{64}  ' + FILL) if padding else None
        original = payload_digest()
        checksum_ready = f'sha256sum {RESET_READY}'
        checksum_line = r'[a-f0-9]{64}  ' + re.escape(RESET_READY)
        reserve_digest = output_line(vm, checksum_ready, checksum_line)
        vm.run('apk --network=no --simulate add /tmp/space-test/update.apk')
        assert output_line(vm, checksum_ready, checksum_line) == reserve_digest
        report['simulation_kept_reserve'] = True
        request = f'{SHELL} install /tmp/space-test/update.apk'
        if args.interrupt:
            vm.run('flock -n -x /lib/apk/db/lock /bin/true')
            vm.run(f'{request} </dev/null >/tmp/apk-space-test.json 2>&1 &')
            checkpoint = 'test -f /tmp/apk-pre-commit-ready'
            vm.run(f'for i in $(seq 1 30); do {checkpoint} && break; sleep 1; done; {checkpoint}', timeout=45)
            vm.run(f'test -f {RESET_READY} && test ! -s {RESET_READY} && ! {PENDING} && '
                   '! flock -n -x /lib/apk/db/lock /bin/true')
            vm.run('. /lib/functions/hg1-factory-reset.sh; '
                   '! hg1_reset_schedule >/tmp/reset-during-apk.log 2>&1 && '
                   'grep -q "Wait for the package manager" /tmp/reset-during-apk.log')
            report['empty_marker_observed_under_apk_lock'] = True
            vm.proc.kill()
            vm.proc.wait(timeout=5)
            vm.close()
            vm = None
            vm = VM(args.kernel, filesystem, args.output / 'after-cut', overlay, network=network)
            vm.boot()
            vm.run(f'for i in $(seq 1 100); do {ready} && break; sleep 1; done; {ready}', timeout=135)
            assert packages() == starting and payload_digest() == original
            if pad_digest:
                assert output_line(vm, f'sha256sum {FILL}', r'[a-f0-9]{64}  ' + FILL) == pad_digest
            vm.run(f'{armed} && ! {PENDING}')
            report['reserve_rearmed_after_interruption'] = True
            vm.reboot_to_exit()
            report['status'] = 'PASS'
            print('PASS Boot rearmed the reserve and kept the packages and user file', flush=True)
            return
        result = json.loads(output_line(vm, request, r'\{.*\}'))
        report['transaction'] = result
        report['free_after_update_kib'] = int(output_line(vm, SPACE, r'\d+'))
        installed = packages()
        changed = payload_digest() != original
        report['package_state'] = {'before': starting[name], 'after': installed[name], 'payload_changed': changed}
        if args.expect_enospc:
            assert result['code'] != 0 and 'No space left on device' in result.get('stderr', '')
            assert installed[name] == starting[name] and changed, 'Expected an installed-database write failure'
        else:
            assert result['code'] == 0, result.get('stderr', result)
            assert installed == {**starting, name: version} and changed
            if args.reset_update:
                assert output_line(vm, checksum_ready, checksum_line) != reserve_digest
        if pad_digest:
            assert output_line(vm, f'sha256sum {FILL}', r'[a-f0-9]{64}  ' + FILL) == pad_digest
        vm.run(f'{armed} && ! {PENDING}')
        report['reserve_present_afterward'] = True
        vm.reboot_to_exit()
        report['status'] = 'PASS'
        print(json.dumps({'transaction_code': result['code'], **report['package_state']}), flush=True)
    except BaseException as error:
        report.update(status='FAIL', error=str(error))
        raise
    finally:
        if vm:
            vm.close()
        server.shutdown()
        server.server_close()
        save(args.output / 'apk-reset-reserve.json', report)


if __name__ == '__main__':
    main()
