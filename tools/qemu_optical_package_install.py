"""Verify installation of signed GPON packages and an optional LuCI upgrade in QEMU."""

import argparse
import functools
import hashlib
import http.server
import json
import re
import ssl
from pathlib import Path
import tarfile
import threading
import urllib.request

from qemu_ethernet_base import VM, check_web, free_port, inputs, record, save


NAME = 'luci-app-hg1'
ASSET = 'luci-static/resources/view/hg1/optics.js'


def served_asset(port):
    # The TLS endpoint is the guest's generated, self-signed uhttpd certificate.
    url = f'https://127.0.0.1:{port}/{ASSET}'
    with urllib.request.urlopen(url, context=ssl._create_unverified_context(), timeout=15) as response:
        if response.status != 200:
            raise RuntimeError('Could not retrieve optical diagnostics over guest HTTPS')
        return hashlib.sha256(response.read()).hexdigest()


def installed(vm):
    lines = vm.run('apk --network=no list --manifest --installed').splitlines()
    return dict(line.split() for line in lines if re.fullmatch(r'[A-Za-z0-9_.+-]+ [^\s]+', line))


def upgrade_luci(vm, port, old, candidate, expected_asset, report, check):
    new = re.fullmatch(r'luci-app-hg1-(\d+)\.apk', candidate.name)[1]
    before = installed(vm)
    assert before[NAME] == old and int(new) > int(old)
    old_asset = served_asset(port)
    # A fictional identity and a disabled test interface exercise saved settings.
    vm.run("uci set gpon.identity.source=manual && uci set gpon.identity.sn=TEST00112233 && "
           "uci set network.qemu_hold=interface && uci set network.qemu_hold.proto=none && "
           "uci set network.qemu_hold.auto=0 && uci commit gpon && uci commit network && "
           "sha256sum /etc/config/gpon /etc/config/network > /tmp/luci-config.sha256")
    vm.run('touch /tmp/luci-indexcache.qemu-upgrade && '
           f'mv /tmp/gpon-apks/{candidate.name} /tmp/upload.apk && apk verify /tmp/upload.apk')
    # This is the same local-upload action and path that LuCI Software calls.
    check('LuCI Software installs the verified update and the package post-install hook runs',
          '/usr/libexec/package-manager-call install /tmp/upload.apk > /tmp/luci-install.json && '
          'test "$(jsonfilter -i /tmp/luci-install.json -e @.code)" = 0 && '
          'test ! -e /tmp/luci-indexcache.qemu-upgrade', timeout=180)
    after = installed(vm)
    expected = dict(before)
    expected[NAME] = new
    if expected != after:
        raise RuntimeError('Unexpected package inventory after the LuCI update')
    check('The upgrade preserves saved GPON and network settings',
          'sha256sum -c /tmp/luci-config.sha256 && test "$(uci -q get gpon.optical.enabled)" = 0')
    check('The updated GPON RPC answers after rpcd reloads',
          'for i in $(seq 1 30); do ubus -S call hg1 status >/tmp/luci-status.json && break; '
          'sleep 1; done; ubus -S call hg1 status >/tmp/luci-status.json && '
          "jsonfilter -i /tmp/luci-status.json -e '@.optical' | grep -q '{'")
    check_web(port)
    digest = served_asset(port)
    if digest != expected_asset:
        raise RuntimeError('HTTPS response differs from the expected optical view')
    check('Guest HTTPS serves the expected optical diagnostics and LuCI login')
    report['luci_upgrade'] = {
        'changed_packages': {NAME: {'from': old, 'to': new}}, 'packages_checked': len(before),
        'apk': record(candidate), 'previous_asset_sha256': old_asset, 'served_asset_sha256': digest,
        'saved_configurations_checked': 2, 'backend': '/usr/libexec/package-manager-call install',
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel', 'rootfs', 'feed', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--overlay-kib', type=int, default=1024, choices=(1024, 1664))
    parser.add_argument('--luci-upgrade', type=Path, help='signed successor luci-app-hg1 APK')
    parser.add_argument('--optics-asset', type=Path,
                        default=Path(__file__).resolve().parents[1] / 'packages/luci-app-hg1/htdocs/optics.js',
                        help='expected optical JavaScript from the candidate source')
    args = parser.parse_args()
    if args.luci_upgrade and not re.fullmatch(r'luci-app-hg1-\d+\.apk', args.luci_upgrade.name):
        parser.error('--luci-upgrade must name a versioned luci-app-hg1 APK')
    image, overlay, report = inputs(args.kernel, args.output, args.rootfs, args.overlay_kib * 1024)
    feed = json.loads((args.feed / 'package-feed.json').read_text())
    assert feed['rootfs']['sha256'] == report['rootfs']['sha256']
    names = ('kmod-hg1-gpon', 'pppoe-discovery', 'gpon-provision', 'luci-app-hg1')
    filenames = [f"{name}-{feed['optional_packages'][name]}.apk" for name in names]
    bundle = args.output / 'gpon-apks.tar'
    report['packages'] = {}
    with tarfile.open(bundle, 'w', dereference=True) as tar:
        for name in filenames:
            apk = args.feed / name
            assert record(apk) == feed['files'][name]
            report['packages'][name] = feed['files'][name]
            tar.add(apk, arcname=name)
        if args.luci_upgrade:
            if args.luci_upgrade.name in filenames:
                parser.error('The upgrade APK must differ from the base LuCI version')
            report['packages'][args.luci_upgrade.name] = record(args.luci_upgrade)
            tar.add(args.luci_upgrade, arcname=args.luci_upgrade.name)
        sums = args.output / 'gpon-apks.sha256'
        sums.write_text(''.join(f"{data['sha256']}  {name}\n" for name, data in report['packages'].items()))
        tar.add(sums, arcname='SHA256SUMS')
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
               'tar -xf /tmp/apks.tar -C /tmp/gpon-apks && '
               '(cd /tmp/gpon-apks && sha256sum -c SHA256SUMS) && apk verify /tmp/gpon-apks/*.apk')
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
        if args.luci_upgrade:
            upgrade_luci(vm, port, feed['optional_packages'][NAME], args.luci_upgrade,
                         record(args.optics_asset)['sha256'], report, check)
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
