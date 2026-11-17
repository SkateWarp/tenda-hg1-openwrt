"""Measure the writable flash cost of the optional signed APK set."""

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
from qemu_control import VM, inputs, record, save


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel', 'rootfs', 'feed', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    filesystem, overlay, report = inputs(args.kernel, args.output, args.rootfs)
    manifest = json.loads((args.feed / 'package-feed.json').read_text())
    assert report['rootfs']['sha256'] == manifest['rootfs']['sha256']
    optional = manifest['optional_packages']
    bundle = args.output / 'optional.tar'
    names = [f'{name}-{version}.apk' for name, version in sorted(optional.items())]
    with tarfile.open(bundle, 'w') as tar:
        for filename in names:
            path = args.feed / filename
            assert record(path) == manifest['files'][filename]
            tar.add(path, arcname=filename)
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(args.output))
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    network = ['-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
               f'guestfwd=tcp:192.168.1.4:80-tcp:127.0.0.1:{server.server_port}',
               '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=']
    vm = None
    report['optional_packages'] = optional
    report['scope'] += ' APK payloads are written on JFFS2 with package scripts disabled.'
    try:
        vm = VM(args.kernel, filesystem, args.output / 'boot', overlay, network=network)
        vm.boot()
        predicate = "grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null"
        vm.run(f'for i in $(seq 1 110); do {predicate} && break; sleep 1; done; {predicate}', timeout=145)
        def capacity():
            line = vm.run("df -k /overlay | awk '$NF == \"/overlay\" {print $2,$3,$4}'")
            values = re.search(r'^(\d+)\s+(\d+)\s+(\d+)\r?$', line, re.M).groups()
            return dict(zip(('total_kib', 'used_kib', 'available_kib'), map(int, values)))
        report['before'] = capacity()
        vm.run('mkdir /tmp/optional && wget -T 25 http://192.168.1.4/optional.tar -O /tmp/optional.tar && '
               'tar -xf /tmp/optional.tar -C /tmp/optional && rm /tmp/optional.tar', timeout=40)
        vm.run('apk --network=no --no-scripts add /tmp/optional/*.apk && sync', timeout=120)
        installed = vm.run('apk --network=no list --installed --manifest').splitlines()
        for pkg, version in optional.items():
            if f'{pkg} {version}' not in installed:
                raise RuntimeError(f'Could not verify installed version of {pkg}')
        vm.run('find /lib/modules -name luna_gpon.ko | grep -q luna_gpon.ko && '
               'test ! -e /sys/module/luna_gpon')
        report['after'] = capacity()
        module_cmd = "find /lib/modules -name luna_gpon.ko -exec sha256sum '{}' ';'"
        digest, = [line.split()[0] for line in vm.run(module_cmd).splitlines()
                   if re.match(r'^[0-9a-f]{64}  /lib/modules/', line)]
        vm.run('uci set system.@system[0].hostname=full-overlay-reset-test; uci commit system; '
               'uci set hg1_services.iptv.enabled=1; uci commit hg1_services; '
               "echo 'synthetic edit' > /etc/omci-mib.conf; /sbin/firstboot -y", timeout=80)
        vm.reboot_to_exit()
        vm.close()
        vm = VM(args.kernel, filesystem, args.output / 'reset', overlay, network=network)
        vm.boot()
        vm.run(f'for i in $(seq 1 110); do {predicate} && break; sleep 1; done; {predicate}', timeout=145)
        restored = vm.run('apk --network=no list --installed --manifest').splitlines()
        for pkg, version in optional.items():
            assert f'{pkg} {version}' in restored
        assert digest in vm.run(module_cmd)
        vm.run('test "$(uci get system.@system[0].hostname)" != full-overlay-reset-test && '
               'cmp /etc/config/hg1_services /usr/share/hg1/factory-defaults/'
               'tenda-hg1-gateway-services/etc/config/hg1_services && '
               'cmp /etc/omci-mib.conf /usr/share/hg1/factory-defaults/omci-mib/etc/omci-mib.conf && '
               'test -L /etc/rc.d/S99hg1-iptv && test ! -e /overlay/.hg1-factory-reset')
        report['after_factory_reset'] = capacity()
        report['reset_proof'] = {'retained_versions': optional, 'gpon_module_sha256': digest,
                                  'defaults_restored': True}
        print('PASS All eight APK versions and the optical module file survived factory reset', flush=True)
        report['status'] = 'PASS'
        print(json.dumps({'status': 'PASS', 'optional_packages': len(optional),
                          'before': report['before'], 'after': report['after']}, indent=2))
        vm.reboot_to_exit()
    except BaseException as error:
        report['status'] = 'FAIL'
        report['error'] = str(error)
        raise
    finally:
        if vm is not None:
            vm.close()
        server.shutdown()
        server.server_close()
        save(args.output / 'full-overlay-reset.json', report)


if __name__ == '__main__':
    main()
