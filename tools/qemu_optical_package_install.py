"""Verify first installation of the signed GPON and LuCI packages in QEMU."""

import argparse
import functools
import http.server
import json
from pathlib import Path
import tarfile
import threading

from qemu_ethernet_base import VM, check_web, free_port, inputs, record, save


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel', 'rootfs', 'feed', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    image, overlay, report = inputs(args.kernel, args.output, args.rootfs)
    feed = json.loads((args.feed / 'package-feed.json').read_text())
    assert feed['rootfs']['sha256'] == report['rootfs']['sha256']
    names = ('kmod-hg1-gpon', 'pppoe-discovery', 'gpon-provision', 'luci-app-hg1')
    filenames = [f"{name}-{feed['optional_packages'][name]}.apk" for name in names]
    bundle = args.output / 'gpon-apks.tar'
    report['packages'] = {}
    with tarfile.open(bundle, 'w') as tar:
        for name in filenames:
            apk = args.feed / name
            assert record(apk) == feed['files'][name]
            report['packages'][name] = feed['files'][name]
            tar.add(apk, arcname=name)
    report['scope'] += ' The board kmod payload is installed with its scripts disabled.'
    report['checks'] = []
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(args.output))
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    port = free_port()
    network = ['-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
               f'hostfwd=tcp:127.0.0.1:{port}-192.168.1.12:443,'
               f'guestfwd=tcp:192.168.1.4:80-tcp:127.0.0.1:{server.server_port}',
               '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=']
    vm = None

    def check(label, command=None, timeout=60):
        if command:
            vm.run(command, timeout=timeout)
        report['checks'].append(label)
        print('PASS', label, flush=True)

    try:
        vm = VM(args.kernel, image, args.output / 'boot', overlay, network=network)
        vm.boot()
        ready = "grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof rpcd >/dev/null"
        vm.run(f'for i in $(seq 1 105); do {ready} && break; sleep 1; done; {ready}', timeout=145)
        check_web(port)
        check('The Ethernet base has LuCI and leaves GPON and its RPC object uninstalled',
              'test -z "$(ubus -S list hg1)" && ! apk info -e kmod-hg1-gpon && '
              '! apk info -e luci-app-hg1')
        vm.run(f'mkdir /tmp/gpon-apks && wget -T 20 http://192.168.1.4/{bundle.name} -O /tmp/apks.tar && '
               'tar -xf /tmp/apks.tar -C /tmp/gpon-apks && apk verify /tmp/gpon-apks/*.apk')
        vm.run(f'apk --network=no --no-scripts add /tmp/gpon-apks/{filenames[0]}')
        command = ' '.join('/tmp/gpon-apks/'+name for name in filenames[1:])
        check('APK installs the signed provisioning and LuCI packages through their normal scripts',
              f'apk --network=no add {command} && apk info -e gpon-provision && apk info -e luci-app-hg1',
              timeout=125)
        check('The LuCI package registers the GPON RPC interface in the same boot',
              'for i in $(seq 1 20); do ubus -S call hg1 status >/dev/null 2>&1 && break; sleep 1; done; '
              'ubus -S call hg1 status >/dev/null && test -r /www/luci-static/resources/view/hg1/optics.js')
        check('The new installation records optical startup as disabled',
              'test "$(uci -q get gpon.optical.enabled)" = 0 && test ! -d /sys/module/luna_gpon')
        check_web(port)
        check('LuCI still responds after package installation')
        vm.reboot_to_exit()
        report['status'] = 'PASS'
    except BaseException as error:
        report.update(status='FAIL', error=str(error))
        raise
    finally:
        if vm:
            vm.close()
        server.shutdown()
        server.server_close()
        save(args.output / 'optical-package-install.json', report)


if __name__ == '__main__':
    main()
