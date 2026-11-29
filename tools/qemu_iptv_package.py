"""Exercise signed IPTV package installation, removal and reset on the MIPS guest."""

import argparse
import functools
import http.server
import json
from pathlib import Path
import shlex
import tarfile
import tempfile
import threading

from qemu_ethernet_base import VM, check_web, free_port, inputs, record, save


GATEWAY = 'tenda-hg1-gateway-services'
IPTV = 'tenda-hg1-iptv'
ACTIVE = ('test "$(uci -q get network.hg1_iptv)" = interface && '
          'grep -q br-hg1-iptv /proc/net/ip_mr_vif && '
          'tc filter show dev gpon0.70 ingress | grep -q br-hg1-iptv')
WITHDRAWN = ('! uci -q get network.hg1_iptv && ! uci -q get firewall.hg1_iptv && '
             '! pidof hg1-omcproxy && ! grep -q br-hg1-iptv /proc/net/ip_mr_vif && '
             '! test -s /var/run/hg1-iptv-filter && ! ip link show dev br-hg1-iptv')
DIAGNOSTICS = ('uci -q show network.hg1_iptv; uci -q show network.hg1_iptv_data; '
               'cat /var/run/hg1-iptv-filter /proc/net/ip_mr_vif; '
               'tc filter show dev gpon0.70 ingress; '
               'ubus call service list \'{"name":"hg1-iptv"}\'; '
               'sha256sum /tmp/iptv-profile /etc/config/hg1_services; '
               'logread | grep -E "hg1-iptv|hg1-omcproxy|hg1-network|procd:" | tail -35')


def ethernet_digest(feed):
    return (feed.get('minimal_rootfs') or feed['rootfs'])['sha256']


def package_version(feed, name):
    if name in feed.get('optional_packages', {}):
        return feed['optional_packages'][name]
    prefix = name + '-'
    matches = [f[len(prefix):-4] for f in feed['files'] if f.startswith(prefix) and f.endswith('.apk')]
    if len(matches) != 1:
        raise ValueError('Expected exactly one matching package for ' + name)
    return matches[0]


def settled(condition, attempts=40):
    # netifd can send successive interface events during one apply. Check
    # twice with a short interval and retry if the service is still restarting.
    return (f'( for i in $(seq 1 {attempts}); do '
            f'( {condition} ) && sleep 2 && ( {condition} ) && exit 0; '
            'sleep 1; done; exit 1 )')


def attach_optical_fixture(vm, keep_modules=()):
    bindings = ''.join(f'mkdir /tmp/lab-modules/{name}; '
                       f'if [ -d /sys/module/{name} ]; then '
                       f'mount -o bind /sys/module/{name} /tmp/lab-modules/{name}; fi; '
                       for name in keep_modules)
    vm.run("set -e; printf 'tenda,hg1\\n' > /tmp/sysinfo/board_name; "
           'mkdir -p /tmp/lab-modules/rtl9602c_eth/parameters /tmp/lab-modules/luna_gpon/parameters; '
           'echo N > /tmp/lab-modules/rtl9602c_eth/parameters/hg1_vlan_passthrough; '
           'echo 0 > /tmp/lab-modules/luna_gpon/parameters/hg1_packet_uni; '
           'echo 0 > /tmp/lab-modules/luna_gpon/parameters/onu_wan_vlan; '
           + bindings + 'mount -o bind /tmp/lab-modules /sys/module; '
           'ip link set eth1 down; ip link set eth1 name gpon0; ip link set gpon0 up')


def check_filter_lifecycle(vm, check):
    helper = '/usr/libexec/hg1-iptv-filters'
    present = vm.run(f'if [ -x {helper} ]; then echo filter-helper-present; fi')
    if 'filter-helper-present' not in present.splitlines():
        return

    prefix = '/tmp/iptv-before-reload'
    for hook in ('ingress', 'egress'):
        vm.run(f'tc -j filter show dev gpon0.70 {hook} > {prefix}-{hook}.json')
    # Ignore tc's chain headers. Each installed rule has an action index.
    verify = '''
import { readfile } from 'fs';
function rule(hook, pref) {
    let rows = json(readfile('/tmp/iptv-before-reload-' + hook + '.json'));
    let found = filter(rows, (r) => r.chain == 0 && r.pref == pref && r.options != null);
    if (length(found) != 1 || length(found[0].options.actions) != 1 ||
        found[0].options.handle != 1 || found[0].options.skip_hw !== true ||
        !(found[0].options.actions[0].index > 0))
        exit(1);
    return found[0];
}
for (let hook in ['ingress', 'egress']) {
    let drop = rule(hook, 26101), act = drop.options.actions[0];
    if (drop.protocol != 'all' || drop.kind != 'matchall' ||
        act.kind != 'gact' || act.control_action.type != 'drop')
        exit(1);
}
let multicast = rule('ingress', 26100), action = multicast.options.actions[0];
if (multicast.protocol != 'ip' || multicast.kind != 'flower' ||
    multicast.options.keys.dst_ip != '224.0.0.0/4' ||
    action.kind != 'mirred' || action.direction != 'ingress' ||
    action.mirred_action != 'redirect' || action.to_dev != 'br-hg1-iptv')
    exit(1);
'''
    check('Both drop guards and the multicast redirect are installed before reapply',
          'ucode -e ' + shlex.quote(' '.join(verify.splitlines())))
    # These independent invocations use the procd lock taken by /etc/rc.common.
    vm.run('/etc/init.d/hg1-iptv start & first=$!; '
           '/etc/init.d/hg1-iptv reload & second=$!; '
           'wait "$first"; first_rc=$?; wait "$second" && test "$first_rc" -eq 0',
           timeout=240)
    unchanged = ' && '.join(
        f'tc -j filter show dev gpon0.70 {hook} > /tmp/iptv-current.json && '
        f'cmp {prefix}-{hook}.json /tmp/iptv-current.json' for hook in ('ingress', 'egress'))
    check('Concurrent service start and reload retain all three actions and both multicast interfaces',
          'pidof hg1-omcproxy && grep -qw br-hg1-iptv /proc/net/ip_mr_vif && '
          'grep -qw br-lan /proc/net/ip_mr_vif && ' + unchanged)

    # This VLAN has no peer outside the private guest. Mimic an unrelated
    # administrator's drop with the same preference, selector and handle.
    vm.run('/etc/init.d/hg1-iptv stop && ! pidof hg1-omcproxy && '
           'test ! -s /var/run/hg1-iptv-filter && '
           '(tc qdisc show dev gpon0.70 | grep -q "^qdisc clsact " || tc qdisc add dev gpon0.70 clsact) && '
           'tc filter add dev gpon0.70 egress pref 26101 protocol all handle 1 matchall skip_hw action drop && '
           'tc -j filter show dev gpon0.70 egress > /tmp/iptv-foreign.json')
    unchanged_foreign = ('tc -j filter show dev gpon0.70 egress > /tmp/iptv-current.json && '
                         'cmp /tmp/iptv-foreign.json /tmp/iptv-current.json')
    check('An unowned drop rule is refused and retains its action index',
          f'! {helper} apply gpon0.70 && ' + unchanged_foreign)
    vm.run('/etc/init.d/hg1-iptv start', check=False)
    check('The proxy stays withdrawn when the data VLAN has a conflicting filter',
          '! pidof hg1-omcproxy && ! grep -qw br-hg1-iptv /proc/net/ip_mr_vif && ' + unchanged_foreign)
    vm.run('/etc/init.d/hg1-iptv stop', check=False)
    check('Service shutdown preserves the foreign filter', unchanged_foreign)
    vm.run('tc filter del dev gpon0.70 egress pref 26101 protocol all handle 1 matchall && '
           '/etc/init.d/hg1-iptv start', timeout=150)
    check('The saved service starts once the conflicting rule is removed', settled(ACTIVE))


def test(kernel, rootfs, feed, predecessor, output, overlay_kib=1024):
    image, overlay, report = inputs(kernel, output, rootfs, overlay_kib * 1024)
    index = json.loads((feed / 'package-feed.json').read_text())
    assert ethernet_digest(index) == report['rootfs']['sha256']
    versions = {name: package_version(index, name) for name in (GATEWAY, IPTV)}
    report['scope'] += ('; the guest substitutes only the board name, optical sysfs parameters and '
                        'Ethernet devices. Package scripts, netifd, firewall4, tc and the proxy are real.')
    report['checks'] = []
    report['packages'] = {}

    vm = None
    with tempfile.TemporaryDirectory(prefix='hg1-iptv-apks-') as temp:
        packages = [(feed, index, GATEWAY), (feed, index, IPTV)]
        if predecessor:
            earlier = json.loads((predecessor / 'package-feed.json').read_text())
            packages.append((predecessor, earlier, GATEWAY))
        paths = []
        with tarfile.open(Path(temp) / 'iptv-apks.tar', 'w', dereference=True) as bundle:
            for directory, package_index, name in packages:
                filename = f"{name}-{package_version(package_index, name)}.apk"
                path = directory / filename
                assert record(path) == package_index['files'][filename]
                bundle.add(path, arcname=filename)
                report['packages'][filename] = package_index['files'][filename]
                paths.append(shlex.quote(f'/tmp/{filename}'))
        gateway, iptv = paths[:2]
        handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=temp)
        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
        threading.Thread(target=server.serve_forever, daemon=True).start()

        def boot(name):
            port = free_port()
            network = [
                '-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
                f'hostfwd=tcp:127.0.0.1:{port}-192.168.1.12:443,'
                f'guestfwd=tcp:192.168.1.4:80-tcp:127.0.0.1:{server.server_port}',
                '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=',
                '-netdev', 'user,id=pon,restrict=on,net=198.18.100.0/24',
                '-device', 'virtio-net-pci,netdev=pon,mac=52:54:00:12:34:02,romfile=',
            ]
            guest = VM(kernel, image, output / name, overlay, network=network)
            ready = ("grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && "
                     "pidof netifd >/dev/null && pidof uhttpd >/dev/null")
            try:
                guest.boot()
                guest.run(f'for i in $(seq 1 110); do {ready} && break; sleep 1; done; {ready}', timeout=145)
                check_web(port)
            except BaseException:
                guest.close()
                raise
            return guest, port

        def check(name, command):
            try:
                vm.run(command, timeout=155)
                check_web(port)
            except RuntimeError:
                report['failed_check'] = name
                report['guest_state'] = vm.run(DIAGNOSTICS, timeout=30, check=False)
                raise
            report['checks'].append(name)
            print('PASS', name, flush=True)

        wait_active = settled(ACTIVE)
        wait_withdrawn = settled(WITHDRAWN, attempts=20)
        installed = (f'apk info -e {GATEWAY} && apk info -e {IPTV} && '
                     'cmp /tmp/iptv-profile /etc/config/hg1_services')
        bridge = ("tc filter show dev gpon0 ingress chain 4093 | grep -q 'vlan_id 60' && "
                  "tc filter show dev eth0 ingress chain 4093 | grep -q 'vlan_id 70'")
        try:
            vm, port = boot('initial')
            vm.run('wget -T 20 http://192.168.1.4/iptv-apks.tar -O /tmp/iptv-apks.tar && '
                   'tar -xf /tmp/iptv-apks.tar -C /tmp')
            checksums = [shlex.quote(f"{digest['sha256']}  /tmp/{filename}")
                         for filename, digest in report['packages'].items()]
            check('The guest received each signed APK with its expected digest',
                  "printf '%s\\n' " + ' '.join(checksums) + " | sha256sum -c -")
            attach_optical_fixture(vm)
            if predecessor:
                vm.run(f'apk --network=no add {paths[2]}')
            else:
                check('The Ethernet base has no IPTV package or multicast proxy',
                      f'! apk info -e {IPTV} && ' + WITHDRAWN)
                vm.run(f'apk --network=no add {gateway} {iptv}', timeout=240)
                check('The signed packages install with the IPTV profile disabled',
                      f'apk info -e {IPTV} && test "$(uci get hg1_services.iptv.enabled)" = 0 && ' + WITHDRAWN)
            rows = ['set hg1.main.mode=router', 'set hg1.main.acceleration=off', 'set hg1.main.ipv6=0',
                    'set network.wan.proto=none', 'set hg1_services.iptv.enabled=1',
                    'set hg1_services.iptv.membership_vid=60', 'set hg1_services.iptv.data_vid=70',
                    'set hg1_services.iptv.proto=static', 'set hg1_services.iptv.address=198.18.60.2/24',
                    'commit hg1', 'commit network', 'commit hg1_services']
            vm.run("printf '%s\\n' " + ' '.join(map(shlex.quote, rows)) + ' | uci batch && '
                   'cp /etc/config/hg1_services /tmp/iptv-profile && /etc/init.d/hg1-network reload',
                   timeout=150)
            if predecessor:
                check('The earlier signed APK supplies the running IPTV proxy', wait_active)
                vm.run(f'apk --network=no add {gateway} {iptv}', timeout=240)
                check('A signed upgrade transfers the live proxy and keeps the edited profile',
                      installed + ' && ' + wait_active)
            else:
                check('The selected VLANs activate the signed IPTV proxy', installed + ' && ' + wait_active)
            check_filter_lifecycle(vm, check)
            vm.run(f'apk --network=no del {IPTV}', timeout=150)
            check('Removing IPTV retires its interfaces, firewall policy, proxy and filters',
                  f'! apk info -e {IPTV} && apk info -e {GATEWAY} && '
                  'cmp /tmp/iptv-profile /etc/config/hg1_services && ' + wait_withdrawn)
            vm.run('uci add_list hg1.main.bridge_vlan=60 && uci add_list hg1.main.bridge_vlan=70 && '
                   'uci commit hg1 && /etc/init.d/hg1-network reload', timeout=150)
            check('The former IPTV VLANs can be reassigned to direct bridging', bridge)
            vm.run(f'apk --network=no add {iptv}', timeout=150)
            check('Reinstall preserves an existing bridge and the inactive saved IPTV profile',
                  installed + ' && ' + bridge + ' && ' + WITHDRAWN)
            vm.run('uci delete hg1.main.bridge_vlan && uci commit hg1 && /etc/init.d/hg1-network reload',
                   timeout=150)
            check('Freeing the VLANs lets the saved IPTV profile run again', installed + ' && ' + wait_active)
            vm.run('/sbin/firstboot -y')
            vm.reboot_to_exit()
            vm.close()
            vm, port = boot('reset')
            check('Factory reset keeps the two APK versions and restores the packaged settings',
                  f'apk list --installed --manifest {GATEWAY} | grep -Fx "{GATEWAY} {versions[GATEWAY]}" && '
                  f'apk list --installed --manifest {IPTV} | grep -Fx "{IPTV} {versions[IPTV]}" && '
                  'cmp /etc/config/hg1_services '
                  '/usr/share/hg1/factory-defaults/tenda-hg1-gateway-services/etc/config/hg1_services && '
                  'test -L /etc/rc.d/S99hg1-iptv && ' + WITHDRAWN)
            report['status'] = 'PASS'
        except BaseException as error:
            report.update(status='FAIL', error=str(error))
            raise
        finally:
            if vm is not None:
                vm.close()
            server.shutdown()
            server.server_close()
            save(output / 'iptv-package.json', report)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('kernel', 'rootfs', 'feed', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--predecessor', type=Path,
                        help='Start with an earlier APK that bundled the IPTV proxy')
    parser.add_argument('--overlay-kib', type=int, default=1024, choices=(1024, 1664))
    test(**vars(parser.parse_args()))


if __name__ == '__main__':
    main()
