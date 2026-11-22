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
from qemu_ethernet_base import check_web, free_port
from qemu_control import VM, inputs, record, save
from qemu_factory_reset import PENDING, RESET_LIBRARY, RESET_READY, interrupt_reset, reset_checkpoint_source

USER_PADDING = '/etc/config/zz_reset_padding'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel', 'rootfs', 'feed', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--reset-library', type=Path,
                        help='Interrupt the reset in QEMU just before clearing its persistent marker')
    parser.add_argument('--near-full', action='store_true',
                        help='Fill the overlay with disposable user configuration before reset')
    parser.add_argument('--expect-optics-off', action='store_true',
                        help='Restore the packaged defaults over a saved enabled optical setting')
    parser.add_argument('--userspace-hooks', action='store_true',
                        help='Run userspace install scripts and verify their effects before and after reset')
    parser.add_argument('--overlay-kib', type=int, default=1024, choices=(1024, 1664))
    args = parser.parse_args()
    filesystem, overlay, report = inputs(args.kernel, args.output, args.rootfs, args.overlay_kib * 1024)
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
        if args.reset_library:
            checkpoint = args.output / 'reset-checkpoint.sh'
            checkpoint.write_text(reset_checkpoint_source(args.reset_library.read_text()))
            tar.add(checkpoint, arcname=checkpoint.name)
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(args.output))
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    port = free_port() if args.userspace_hooks else None
    forward = f'hostfwd=tcp:127.0.0.1:{port}-192.168.1.12:443,' if port else ''
    network = ['-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
               f'{forward}guestfwd=tcp:192.168.1.4:80-tcp:127.0.0.1:{server.server_port}',
               '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=']
    vm = None
    report['optional_packages'] = optional
    if args.userspace_hooks:
        report['scope'] += (' Userspace APKs run their normal install scripts. Kernel APKs skip install '
                            'scripts on the Malta control kernel.')
    else:
        report['scope'] += ' APK payloads are written on JFFS2 with package scripts disabled.'

    def check_userspace():
        vm.run('ubus -t 30 wait_for hg1 && '
               'test -L /etc/rc.d/S99hg1-iptv && test -L /etc/rc.d/S98hg1-sip-proxy && '
               'test "$(uci -q get gpon.optical.enabled)" = 0 && '
               'test "$(uci -q get hg1_services.voice.enabled)" = 0 && '
               'test ! -e /var/run/hg1-sip-proxy/siproxd && ! pidof siproxd')
        check_web(port)
    try:
        vm = VM(args.kernel, filesystem, args.output / 'boot', overlay, network=network)
        vm.boot()
        predicate = "grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null"
        vm.run(f'for i in $(seq 1 110); do {predicate} && break; sleep 1; done; {predicate}', timeout=145)
        if args.near_full:
            prepared = f'test -f {RESET_READY} && test "$(stat -c %s {RESET_READY})" -eq 32768'
            vm.run(f'for i in $(seq 1 20); do {prepared} && break; sleep 1; done; {prepared}')
        def capacity():
            line = vm.run("df -k /overlay | awk '$NF == \"/overlay\" {print $2,$3,$4}'")
            values = re.search(r'^(\d+)\s+(\d+)\s+(\d+)\r?$', line, re.M).groups()
            return dict(zip(('total_kib', 'used_kib', 'available_kib'), map(int, values)))
        report['before'] = capacity()
        vm.run('mkdir /tmp/optional && wget -T 25 http://192.168.1.4/optional.tar -O /tmp/optional.tar && '
               'tar -xf /tmp/optional.tar -C /tmp/optional && rm /tmp/optional.tar', timeout=40)
        if args.userspace_hooks:
            # The SIP helper APK requires gateway-services, while the optical userspace needs its kmod.
            gateway = 'tenda-hg1-gateway-services'
            order = ([gateway], [pkg for pkg in optional if pkg.startswith('kmod-')],
                     [pkg for pkg in optional if pkg != gateway and not pkg.startswith('kmod-')])
            for group in order:
                paths = ' '.join(f'/tmp/optional/{pkg}-{optional[pkg]}.apk' for pkg in group)
                options = '--no-scripts ' if group == order[1] else ''
                vm.run(f'apk --network=no {options}add {paths} && sync', timeout=180)
            check_userspace()
            vm.run("uci set hg1_services.voice.enabled=1 && uci commit hg1_services && "
                   "printf '%s\\n' local-reset-test local-reset-test | passwd root >/dev/null 2>&1 && "
                   "awk -F: '$1 == \"root\" {print $2}' /etc/shadow > /tmp/root-password && "
                   "awk -F: '$1 == \"root\" {print $2}' /rom/etc/shadow | "
                   "{ ! cmp -s /tmp/root-password -; } && rm /tmp/root-password")
        else:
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
        proxy = 'tenda-hg1-sip-proxy' in optional
        if proxy:
            proxy_cmd = 'sha256sum /usr/libexec/hg1-siproxd.xz'
            proxy_digest, = [line.split()[0] for line in vm.run(proxy_cmd).splitlines()
                             if re.match(r'^[0-9a-f]{64}  /usr/libexec/hg1-siproxd.xz$', line)]
        if args.reset_library:
            source_digest = record(args.reset_library)['sha256']
            checkpoint_digest = record(checkpoint)['sha256']
            installed_checkpoint = f'/tmp/optional/{checkpoint.name}'
            vm.run(f'test "$(sha256sum {RESET_LIBRARY} | cut -d" " -f1)" = {source_digest} && '
                   f'test "$(sha256sum {installed_checkpoint} | cut -d" " -f1)" = {checkpoint_digest} && '
                   f'cat {installed_checkpoint} > {RESET_LIBRARY}')
        vm.run('uci set system.@system[0].hostname=full-overlay-reset-test && uci commit system && '
               'uci set hg1_services.iptv.enabled=1 && uci commit hg1_services && '
               "echo 'synthetic edit' > /etc/omci-mib.conf")
        if args.expect_optics_off:
            vm.run('uci set gpon.optical=optical && uci set gpon.optical.enabled=1 && uci commit gpon')
        if args.userspace_hooks:
            vm.run('test "$(uci -q get hg1_services.voice.enabled)" = 1 && '
                   'test "$(uci -q get hg1_services.iptv.enabled)" = 1 && '
                   'test "$(uci -q get system.@system[0].hostname)" = full-overlay-reset-test && '
                   'grep -Fqx "synthetic edit" /etc/omci-mib.conf && sync')
            if args.expect_optics_off:
                vm.run('test "$(uci -q get gpon.optical.enabled)" = 1')
        if args.near_full:
            vm.run('rm -f /etc/config/dhcp')
            available = capacity()['available_kib']
            if available < 24:
                raise RuntimeError('Could not reserve a substantial user file to reclaim during reset')
            vm.run(f"( dd if=/dev/urandom of={USER_PADDING} bs=1024 count={available - 4} "
                   "2>/tmp/reset-fill.log || grep -q 'No space left on device' /tmp/reset-fill.log ) && "
                   f'test "$(wc -c < {USER_PADDING})" -ge 16384 && sync')
            report['before_reset'] = capacity()
            if report['before_reset']['available_kib'] > 28:
                raise RuntimeError('The user configuration did not fill the overlay')
        vm.run(f'/sbin/firstboot -y && {PENDING}', timeout=80)
        if args.near_full:
            report['after_request'] = capacity()
        vm.reboot_to_exit()
        vm.close()
        vm = None
        if args.reset_library:
            interrupt_reset(args.kernel, filesystem, args.output / 'interrupted', overlay, network=network)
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
               f'test -L /etc/rc.d/S99hg1-iptv && ! {PENDING} && '
               'test ! -d /tmp/.hg1-factory-reset-defaults && ! grep -q " /etc/uci-defaults " /proc/mounts')
        if proxy:
            assert proxy_digest in vm.run(proxy_cmd)
            vm.run('test -L /etc/rc.d/S98hg1-sip-proxy && ! pidof siproxd')
            vm.run('! apk info -e tenda-hg1-sip-binary || { '
                   'cmp /rom/usr/libexec/hg1-siproxd.xz /usr/libexec/hg1-siproxd.xz && '
                   'test ! -e /overlay/upper/usr/libexec/hg1-siproxd.xz; }')
        report['after_factory_reset'] = capacity()
        report['reset_proof'] = {'retained_versions': optional, 'gpon_module_sha256': digest,
                                  'defaults_restored': True}
        if args.userspace_hooks:
            check_userspace()
            vm.run("awk -F: '$1 == \"root\" {print $2}' /etc/shadow > /tmp/root-password && "
                   "awk -F: '$1 == \"root\" {print $2}' /rom/etc/shadow | "
                   "cmp -s /tmp/root-password - && rm /tmp/root-password")
            report['reset_proof']['userspace_hooks'] = True
            report['reset_proof']['luci_https_and_rpc_before_and_after_reset'] = True
            report['reset_proof']['root_password_restored'] = True
        if proxy:
            report['reset_proof']['sip_proxy_archive_sha256'] = proxy_digest
        if args.reset_library:
            vm.run(f'cmp /rom{RESET_LIBRARY} {RESET_LIBRARY}')
            report['reset_proof']['resumed_after_interruption'] = True
        if args.near_full:
            vm.run(f'test ! -e {USER_PADDING} && test -s /etc/config/dhcp && {prepared}')
            report['reset_proof']['reclaimed_user_configuration'] = True
            report['reset_proof']['ready_for_next_reset'] = True
        if args.expect_optics_off:
            vm.run('test "$(uci -q get gpon.optical.enabled)" = 0')
            report['reset_proof']['optical_startup_disabled'] = True
        print(f'PASS All {len(optional)} optional APK versions and the optical module file survived factory reset',
              flush=True)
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
