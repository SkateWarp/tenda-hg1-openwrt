"""Boot the exact Ethernet base and exercise management and a real optional APK."""

import argparse
import functools
import http.server
import json
from pathlib import Path
import socket
import ssl
import sys
import threading
import time
import urllib.error
import urllib.request

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'overlay/tools/tenda-hg1'))
from qemu_control import VM, inputs, record, save


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def check_web(port):
    ctx = ssl._create_unverified_context()
    url = f'https://127.0.0.1:{port}/cgi-bin/luci/'
    deadline = time.monotonic() + 40
    while time.monotonic() < deadline:
        try:
            with urllib.request.urlopen(url, context=ctx, timeout=4) as response:
                body = response.read(262144)
                if response.status == 200 and b'luci-static' in body:
                    return
        except urllib.error.HTTPError as error:
            if error.code == 403 and b'luci-static' in error.read(262144):
                return
        except OSError:
            pass
        time.sleep(0.5)
    raise RuntimeError('No LuCI login through the emulated Ethernet link')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('kernel', 'rootfs', 'feed', 'output'):
        parser.add_argument('--' + key, required=True, type=Path)
    parser.add_argument('--software-feed', action='store_true',
                        help='Exercise the LuCI Software backend using the signed LAN repository')
    args = parser.parse_args()
    image, overlay, report = inputs(args.kernel, args.output, args.rootfs)
    feed = json.loads((args.feed / 'package-feed.json').read_text())
    assert feed['rootfs']['sha256'] == report['rootfs']['sha256']
    version = feed['optional_packages']['omci-mib']
    package = f'omci-mib-{version}.apk'
    package_digest = record(args.feed / package)
    assert package_digest == feed['files'][package]
    report['optional_package'] = {'name': 'omci-mib', 'version': version, **package_digest}
    report['checks'] = []
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(args.feed))
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    def started(label):
        port = free_port()
        # A repository transaction opens a new HTTP connection for each APK.
        feed_link = (f'cmd:nc 127.0.0.1 {server.server_port}' if args.software_feed
                     else f'tcp:127.0.0.1:{server.server_port}')
        net = ['-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
               f'hostfwd=tcp:127.0.0.1:{port}-192.168.1.12:443,'
               f'guestfwd=tcp:192.168.1.4:80-{feed_link}',
               '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=']
        vm = VM(args.kernel, image, args.output / label, overlay, network=net)
        predicate = ("grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && "
                     'pidof uhttpd >/dev/null && pidof dropbear >/dev/null')
        try:
            vm.boot()
            vm.run(f'for i in $(seq 1 110); do {predicate} && break; sleep 1; done; {predicate}', timeout=145)
        except BaseException:
            vm.close()
            raise
        return vm, port

    def check(name, cmd=None):
        if cmd:
            vm.run(cmd)
        report['checks'].append(name)
        print('PASS', name, flush=True)

    signed = f'/tmp/{package}'
    installed = f'apk --network=no list --manifest --installed omci-mib | grep -Fx "omci-mib {version}"'
    absence = ('! apk info -e gpon-provision && ! apk info -e kmod-hg1-gpon && '
               'test ! -e /sys/module/luna_gpon && test ! -e /proc/gpon_health')
    vm = None
    try:
        vm, port = started('base')
        check('Ethernet management boots with a persistent JFFS2 overlay')
        check('The optical APK, initialization service and running optical driver are absent', absence)
        check_web(port)
        check('The LuCI login page responds over Ethernet')
        check('The standard Software view and SSH are installed',
              'test -f /www/luci-static/resources/view/package-manager.js && test -x /usr/sbin/dropbear')
        if args.software_feed:
            backend = '/usr/libexec/package-manager-call'
            iptv = 'tenda-hg1-iptv'
            gateway = 'tenda-hg1-gateway-services'
            vm.run(f'! apk info -e {iptv} && ! apk info -e {gateway} && '
                   'echo http://192.168.1.4/packages.adb >> /etc/apk/repositories.d/customfeeds.list')
            for action in ('update', f'install {iptv}'):
                if action.startswith('install'):
                    vm.run(f"{backend} list-available > /tmp/catalog && "
                           f"jsonfilter -i /tmp/catalog -e '@[*].name' | grep -Fxq {iptv}")
                vm.run(f'{backend} {action} > /tmp/software-result && '
                       'test "$(jsonfilter -i /tmp/software-result -e @.code)" = 0', timeout=120)
            for name in (gateway, iptv):
                expected = feed['optional_packages'][name]
                vm.run(f'apk --network=no list --manifest --installed {name} | grep -Fx "{name} {expected}"')
            check('LuCI Software refreshes a signed LAN index and installs IPTV with its gateway dependency',
                  'test -x /usr/libexec/hg1-omcproxy && test -L /etc/rc.d/S99hg1-iptv && '
                  'test "$(uci get hg1_services.iptv.enabled)" = 0 && ' + absence)
        vm.run(f'wget -T 20 http://192.168.1.4/{package} -O {signed} && '
               f"test \"$(sha256sum {signed} | cut -d' ' -f1)\" = {package_digest['sha256']}")
        check('The target APK manager installs the real signed OMCI tool independently',
              f'apk --network=no add {signed} && {installed} && test -x /usr/sbin/omci-mib && {absence}')
        vm.run('uci set system.@system[0].hostname=base-test; uci commit system; '
               "echo 'edited' > /etc/omci-mib.conf; sync")
        vm.reboot_to_exit()
        vm.close()
        vm, port = started('persisted')
        check('The Ethernet settings and optional APK survive a regular reboot',
              'test "$(uci get system.@system[0].hostname)" = base-test && '
              f'grep -qx edited /etc/omci-mib.conf && {installed}')
        check('The factory reset is scheduled from the normal entry point', '/sbin/firstboot -y')
        vm.reboot_to_exit()
        vm.close()
        vm, port = started('reset')
        check('Factory reset restores configured defaults and keeps the optional APK version',
              'test "$(uci get system.@system[0].hostname)" != base-test && '
              f'{installed} && {absence} && cmp /etc/omci-mib.conf '
              '/usr/share/hg1/factory-defaults/omci-mib/etc/omci-mib.conf')
        check_web(port)
        check('Ethernet LuCI responds after factory reset')
        vm.reboot_to_exit()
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
        save(args.output / 'ethernet-base.json', report)


if __name__ == '__main__':
    main()
