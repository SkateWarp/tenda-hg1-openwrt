#!/usr/bin/env python3
"""Real HG1 MIPS userspace routing and VLAN tests on a Malta control kernel.

All TAPs, veths, bridges, PPP servers and routes live in private namespaces.
The guest rootfs is unchanged. VirtIO eth1 is renamed gpon0 in the guest only;
the hardware-gated HG1 apply operation is not bypassed or claimed as tested.
"""
import argparse
import ipaddress
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import signal
import socket
import subprocess as sp
import sys
import time

from qemu_control import ROOT, VM, inputs, save
from network_lab import frames, packet_receiver

SELF = str(Path(__file__).resolve())


def run(*args, **kwargs):
    result = sp.run(args, text=True, stdout=sp.PIPE, stderr=sp.PIPE, **kwargs)
    if result.returncode:
        raise RuntimeError(repr(args)+': '+result.stdout+result.stderr)
    return result.stdout


def wait_for(predicate, seconds=15):
    deadline = time.monotonic()+seconds
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(.1)
    raise RuntimeError('Timed out waiting for lab state')


def lab(kernel, output, parent_net, parent_mnt, *, half_bridge=False, gateway_services=False,
        gateway_dhcp=False, pppoe_ipv6=False, ipoe_ipv6=False, named_qinq=False, rootfs_source=None,
        pppoe_ipv6_bridge=False):
    if (os.geteuid() != 0 or os.getpid() != 1 or
            os.readlink('/proc/self/ns/net') == parent_net or
            os.readlink('/proc/self/ns/mnt') == parent_mnt):
        raise RuntimeError('Refusing to touch networking outside private lab namespaces')
    run('mount', '-t', 'tmpfs', '-o', 'size=4m', 'tmpfs', '/run')
    run('mount', '-t', 'tmpfs', '-o', 'size=4m', 'tmpfs', '/etc/ppp')
    pppoe_ipv6 = pppoe_ipv6 or pppoe_ipv6_bridge
    overlay_kib = 1664 if pppoe_ipv6_bridge else 1024
    rootfs, overlay, report = inputs(kernel, output, rootfs_source, overlay_kib * 1024)
    report.update({'checks': [], 'network_isolated': True,
                   'virtual_nic': {'model': 'virtio-net-pci', 'ctrl_vlan': False,
                                   'reason': 'The HG1 WAN driver does not advertise a hardware VLAN receive filter; provider tags must reach tc before local VLAN demultiplexing.'},
                   'policy_scope': 'Target hg1-network plan, UCI/netifd/firewall and exact nft '
                                   'guard rules; hardware-gated apply and ASIC mode switch are not exercised'})
    vm = None
    children = []
    handles = []
    ipv6 = pppoe_ipv6 or ipoe_ipv6
    access_vid = 100 if half_bridge else 20
    access_device = f'ac0.{access_vid}'
    wan_device = f'gpon0.{access_vid}' if ipoe_ipv6 else 'pppoe-wan'
    wan_mtu = 1500 if ipoe_ipv6 else 1492
    wan6_interface = 'wan6' if ipoe_ipv6 else 'wan_6'

    def check(name, value, **details):
        report['checks'].append(dict(name=name, passed=bool(value), **details))
        print(('PASS ' if value else 'FAIL ')+name, flush=True)
        if not value:
            raise AssertionError(name)

    def spawn(command, label):
        handle = (output/(label+'.log')).open('w')
        handles.append(handle)
        proc = sp.Popen(command, stdout=handle, stderr=sp.STDOUT)
        children.append(proc)
        return proc

    def nsargs(proc, *command):
        return ['nsenter', '-t', str(proc.pid), '-n', '--']+list(command)

    def ns(proc, *command, **kwargs):
        return run(*nsargs(proc, *command), **kwargs)

    try:
        ac = spawn(['unshare', '--net', 'sleep', '1200'], 'ac-namespace')
        client = spawn(['unshare', '--net', 'sleep', '1200'], 'client-namespace')
        for proc in (ac, client):
            wait_for(lambda: os.readlink('/proc/%d/ns/net' % proc.pid) != os.readlink('/proc/self/ns/net'))
            ns(proc, 'ip', 'link', 'set', 'lo', 'up')
        run('ip', 'link', 'set', 'lo', 'up')
        for label, proc, peer in (('lan', client, 'client0'), ('wan', ac, 'ac0')):
            run('ip', 'link', 'add', 'br-'+label, 'type', 'bridge')
            run('ip', 'tuntap', 'add', 'tap-'+label, 'mode', 'tap')
            run('ip', 'link', 'add', 'host-'+label, 'type', 'veth', 'peer', 'name', peer)
            run('ip', 'link', 'set', peer, 'netns', str(proc.pid))
            for dev in ('tap-'+label, 'host-'+label):
                run('ip', 'link', 'set', dev, 'master', 'br-'+label)
                run('ip', 'link', 'set', dev, 'up')
            run('ip', 'link', 'set', 'br-'+label, 'up')
            ns(proc, 'ip', 'link', 'set', peer, 'up')
        ns(ac, 'ip', 'addr', 'add', '203.0.113.8/32', 'dev', 'lo')
        ipv6_peer = '2001:db8:feed::8'
        if ipv6:
            ns(ac, 'sysctl', '-qw', 'net.ipv6.conf.all.forwarding=1')
            ns(ac, 'ip', '-6', 'addr', 'add', ipv6_peer + '/128', 'dev', 'lo')
            ns(client, 'sysctl', '-qw', 'net.ipv6.conf.client0.accept_ra=2',
               'net.ipv6.conf.client0.autoconf=1')
        carrier = 'ac0'
        if named_qinq:
            carrier = 'provider400'
            ns(ac, 'ip', 'link', 'add', 'link', 'ac0', 'name', carrier, 'type', 'vlan',
               'protocol', '802.1ad', 'id', '400')
            ns(ac, 'ip', 'link', 'set', carrier, 'up')
        ns(ac, 'ip', 'link', 'add', 'link', carrier, 'name', access_device, 'type', 'vlan', 'id', str(access_vid))
        ns(ac, 'ip', 'link', 'set', access_device, 'up')
        options = output/'ac-options'

        def server(address):
            return spawn(nsargs(ac, 'pppoe-server', '-F', '-I', access_device, '-L', '198.51.100.1',
                                '-R', address, '-k', '-N', '1', '-O', str(options),
                                '-q', '/usr/sbin/pppd', '-Q', '/usr/sbin/pppoe'), 'ac-'+address)

        def dhcp_server(vid, address, gateway):
            label = f'dhcp-{address}'
            process = spawn(nsargs(ac, 'dnsmasq', '--conf-file=/dev/null', '--keep-in-foreground',
                                   '--user=root', '--group=root', '--port=0', '--pid-file=',
                                   '--bind-interfaces', '--except-interface=lo', f'--interface=ac0.{vid}',
                                   '--dhcp-authoritative', '--no-ping', '--log-dhcp', '--log-facility=-',
                                   f'--dhcp-range={address},{address},255.255.255.0,2m',
                                   f'--dhcp-option=3,{gateway}', f'--dhcp-leasefile={output / label}.leases'), label)
            wait_for(lambda: 'IP range' in (output/(label+'.log')).read_text())
            return process

        if ipoe_ipv6:
            ns(ac, 'ip', 'addr', 'add', '198.51.100.1/24', 'dev', access_device)
            ac_server = dhcp_server(20, '198.51.100.42', '198.51.100.1')
        else:
            # A lost PADT during a VLAN/link change must not occupy the lab's
            # only session forever. Keep the single-client limit and client
            # deadline; let the AC detect an unresponsive old PPP peer.
            options.write_text('noauth\nnobsdcomp\nnodeflate\nnovj\n'
                               'lcp-echo-interval 2\nlcp-echo-failure 3\n'
                               'debug\nhide-password\nlogfile ' + shlex.quote(str(output/'ac-pppd.log')) + '\n'
                               'ip-up-script /bin/true\nip-down-script /bin/true\n' +
                               ('+ipv6\nipv6 ::a,\n' if pppoe_ipv6 else ''))
            report['ac_liveness'] = {'session_limit': 1, 'lcp_echo_interval_seconds': 2,
                                     'lcp_echo_failure': 3, 'client_wait_seconds': 60,
                                     'scope': 'Laboratory AC policy, not an ISP timeout guarantee'}
            ac_server = server('198.51.100.42')
            # An access concentrator failure and a missing provider tag can
            # both look like a PPPoE discovery timeout inside the guest.
            if named_qinq:
                capture = spawn(['tcpdump', '-U', '-n', '-i', 'tap-wan', '-s', '128', '-w',
                                str(output/'qinq-provider.pcap')], 'qinq-provider')
                wait_for(lambda: 'listening on' in (output/'qinq-provider.log').read_text())
            else:
                spawn(nsargs(ac, 'tcpdump', '-U', '-n', '-i', 'ac0', '-s', '192',
                             '-w', str(output/'pppoe-discovery.pcap'),
                             'ether proto 0x8863 or (vlan and ether proto 0x8863)'),
                      'pppoe-discovery')
        network = []
        for index, label in enumerate(('lan', 'wan')):
            network += ['-netdev', 'tap,id='+label+',ifname=tap-'+label+',script=no,downscript=no',
                        '-device', 'virtio-net-pci,netdev='+label+',mac=52:54:00:12:34:0'+str(index+1)+',romfile=,ctrl_vlan=off']
        vm = VM(kernel, rootfs, output/'boot', overlay, network=network)
        vm.boot()
        vm.run("for i in $(seq 1 80); do grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof netifd >/dev/null && break; sleep 1; done; grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts", timeout=100)
        # Exercise the boot default with the real target UCI and firewall.
        # netifd has no active LAN here: a later hotplug reload must not be
        # needed to associate incoming br-lan packets with the LAN zone.
        vm.run('/etc/init.d/network stop', timeout=90)
        vm.run('test ! -e /sys/class/net/br-lan; '
               'test ! -e /rom/etc/uci-defaults/26_wan_zone_pppoe; '
               'test "$(uci -q get firewall.@zone[0].device)" = br-lan')
        vm.run('/etc/init.d/firewall restart; nft list chain inet fw4 input > /tmp/hg1-early-input; '
               'grep -Fq \'iifname "br-lan" jump input_lan\' /tmp/hg1-early-input', timeout=90)
        check('Target firewall selects the LAN zone before the bridge exists', True)
        vm.run('uci add_list firewall.@zone[0].device=hg1-test0; uci commit firewall; '
               'sh /rom/etc/uci-defaults/26_zone_devices; uci export firewall > /tmp/hg1-zones; '
               'sh /rom/etc/uci-defaults/26_zone_devices; uci export firewall > /tmp/hg1-zones-again; '
               'cmp /tmp/hg1-zones /tmp/hg1-zones-again; '
               'test "$(uci -q get firewall.@zone[0].device)" = "hg1-test0 br-lan"; '
               'case " $(uci -q get firewall.@zone[1].device) " in *" pppoe-wan "*) ;; *) exit 1;; esac; '
               'uci del_list firewall.@zone[0].device=hg1-test0; uci commit firewall')
        check('Zone default preserves extra devices and is stable on repeated execution', True)
        def apply_router_policy():
            vm.run('set -e; hg1-network plan > /tmp/hg1-service-plan; '
                   'hg1-vlan render > /tmp/hg1-service-vlans; /etc/init.d/network stop; '
                   'uci batch < /tmp/hg1-service-plan; hg1-vlan apply /tmp/hg1-service-vlans; '
                   '/etc/init.d/network start; /etc/init.d/firewall restart', timeout=180)

        def bridge_packets(phase, *, translated=False, enabled=True):
            from vlan_packet_lab import bridge_suite
            packet_program = str(Path(ROOT/'tools/tenda-hg1/vlan_packet_lab.py').resolve())
            for source, srcdev, dest, dstdev, direction in (
                (ac, 'ac0', client, 'client0', 'downstream'),
                (client, 'client0', ac, 'ac0', 'upstream'),
            ):
                label = phase+'-'+direction
                packet_file = output/(label+'-packets.json')
                cases = bridge_suite(direction, translated=translated, enabled=enabled,
                                     bridge_vid=401 if named_qinq else 400,
                                     blocked_qinq=(400, 20) if named_qinq else None)
                packet_file.write_text(json.dumps(cases))
                result = output/(label+'.json')
                rx = spawn(nsargs(dest, sys.executable, packet_program, 'rx', dstdev,
                                  str(packet_file), str(result)), label+'-rx')
                wait_for(lambda: Path(str(result)+'.ready').exists())
                ns(source, sys.executable, packet_program, 'tx', srcdev, str(packet_file))
                rx.wait(timeout=40)
                counts = json.loads(result.read_text())
                check(label+' preserves selected frame bytes and keeps the other VLANs local',
                      rx.returncode == 0 and counts['missing'] == counts['modified'] == 0, **counts)

        vm.run('ip link set eth1 down; ip link set eth1 name gpon0')
        config = ["rename network.@device[0]=hg1_bridge", 'set network.lan.ipaddr=192.0.2.1',
                  'set network.lan.netmask=255.255.255.0', f'set network.wan.device=gpon0.{access_vid}',
                  'set network.wan.mtu=' + str(wan_mtu),
                  'set hg1.main.mode=router', 'set hg1.main.acceleration=off',
                  'set hg1.main.ipv6=' + ('auto' if ipv6 else '0'),
                  'set dhcp.lan.start=100', 'set dhcp.lan.limit=1']
        if named_qinq:
            config += ['set network.wan.device=customer',
                       'set network.customer=device', 'set network.customer.type=8021q',
                       'set network.customer.name=customer', 'set network.customer.ifname=operator',
                       'set network.customer.vid=20',
                       'set network.operator=device', 'set network.operator.type=8021ad',
                       'set network.operator.name=operator', 'set network.operator.ifname=gpon0',
                       'set network.operator.vid=400', 'set hg1.main.acceleration=hardware',
                       'set hg1.main.omci_policy=manual']
        if ipoe_ipv6:
            config += ['set network.wan.proto=dhcp', 'add_list hg1.main.bridge_vlan=400']
        else:
            config += ['set network.wan.proto=pppoe', 'set network.wan.username=hg1lab',
                       'set network.wan.password=synthetic-lab-only',
                       'set network.wan.keepalive=3,2', 'set network.wan.holdoff=1']
        if half_bridge:
            config.extend(['set hg1.main.omci_policy=manual', 'set network.wan.ipv6=0'])
        if pppoe_ipv6_bridge:
            config.append('add_list hg1.main.bridge_vlan=400')
        config += ['commit network', 'commit hg1', 'commit dhcp']
        vm.run("printf '%s\\n' "+' '.join(shlex.quote(line) for line in config)+' | uci batch')
        def reject_outer_bridge():
            vm.run("set -e; uci add_list hg1.main.bridge_vlan=400; "
                   "if hg1-vlan render >/tmp/bad-batch 2>/tmp/why; then "
                   "grep 'vlan_id 400 action mirred' /tmp/bad-batch; exit 1; fi; "
                   "test ! -s /tmp/bad-batch; grep -Fq 'VLAN 400 is already assigned to wan' /tmp/why; "
                   "if hg1-network plan >/tmp/bad-plan 2>/tmp/why; then exit 1; fi; "
                   "test ! -s /tmp/bad-plan; uci revert hg1")
        if named_qinq:
            vm.run("set -e; hg1-network status > /tmp/hg1-qinq-policy; "
                   "grep -qx hardware_fallback=wan /tmp/hg1-qinq-policy; "
                   "grep -qx flow_offloading=1 /tmp/hg1-qinq-policy; "
                   "grep -qx flow_offloading_hw=0 /tmp/hg1-qinq-policy; "
                   "hg1-network plan > /tmp/hg1-policy; "
                   'grep -Fqx "set firewall.@defaults[0].flow_offloading_hw=0" /tmp/hg1-policy; '
                   "uci add_list hg1.main.bridge_vlan=401; uci commit hg1")
            check('A routed QinQ WAN requesting hardware acceleration selects software before any direct VLAN is added', True)
            reject_outer_bridge()
            check('Named customer WAN reserves outer VID 400 before network startup', True)
        if ipv6:
            # Malta skips the board-gated 10-hg1-validation defaults. Match
            # the HG1 LAN prefix policy without changing the guest board name.
            vm.run('uci -q delete network.lan.ip6class; uci commit network')
        if ipoe_ipv6 or named_qinq or pppoe_ipv6_bridge:
            apply_router_policy()
            vm.run('/etc/init.d/dnsmasq restart')
        else:
            vm.run('/usr/sbin/hg1-network plan > /tmp/hg1-policy; uci batch < /tmp/hg1-policy; '
                   '/etc/init.d/network restart; /etc/init.d/firewall restart; /etc/init.d/dnsmasq restart', timeout=180)
        if ipv6:
            vm.run('/etc/init.d/odhcpd restart; test "$(uci get network.wan.ipv6)" = auto && '
                   f'test "$(uci get network.wan6.auto)" = {int(ipoe_ipv6)} && '
                   'test "$(uci get dhcp.lan.ra)" = server')

        def wait_wan(address):
            # Point-to-point ip output places 'peer' after the local address,
            # not '/prefix'. Use the literal address on this specific device;
            # command also bypasses the interactive profile's colored alias.
            assigned = f"command ip -o -4 addr show dev {wan_device} 2>/dev/null | grep -Fq '{address}'"
            vm.run(f'for i in $(seq 1 60); do {assigned} && break; sleep 1; done; {assigned}', timeout=85)
            vm.run('ubus call network.interface.wan status; ip route; nft list table inet fw4')

        def start_ipv6_provider(prefix, label):
            # Configure the upstream return route. The guest learns its
            # prefix through DHCPv6 and the LAN host obtains its address by RA.
            provider_link = access_device if ipoe_ipv6 else 'ppp0'
            wait_for(lambda: 'fe80::' in ns(ac, 'ip', '-o', '-6', 'addr', 'show',
                                           'dev', provider_link, 'scope', 'link'), seconds=30)
            ns(ac, 'ip', '-6', 'addr', 'replace', '2001:db8:ffff::a/64', 'dev', provider_link, 'nodad')
            next_hop = []
            if ipoe_ipv6:
                addr_cmd = f'command ip -o -6 addr show dev {wan_device} scope link'
                addr_line = vm.run(f'{addr_cmd} > /tmp/hg1-ipv6-link; cat /tmp/hg1-ipv6-link')
                link_local = re.search(r'(?m)^\d+: .*?\binet6 (fe80::[\da-f:]+)/', addr_line)
                if link_local is None:
                    raise RuntimeError('Tagged IPoE WAN did not obtain an IPv6 link-local address')
                next_hop = ['via', str(ipaddress.IPv6Address(link_local[1]))]
            ns(ac, 'ip', '-6', 'route', 'replace', str(prefix), *next_hop, 'dev', provider_link)
            dhcp = output / ('dhcp6-' + label + '.json')
            dhcp.write_text(json.dumps({'Dhcp6': {
                'interfaces-config': {'interfaces': [provider_link]},
                'lease-database': {'type': 'memfile', 'persist': False},
                'server-id': {'type': 'EN', 'enterprise-id': 32473, 'identifier': '686731', 'persist': False},
                'preferred-lifetime': 180,
                'valid-lifetime': 300,
                'subnet6': [{'id': 1, 'subnet': '2001:db8:ffff::/64', 'interface': provider_link,
                             'pd-pools': [{'prefix': str(prefix.network_address),
                                           'prefix-len': prefix.prefixlen,
                                           'delegated-len': prefix.prefixlen}]}],
            }}, indent=2) + '\n')
            router = output / ('ra-' + label + '.conf')
            router.write_text(f'interface {provider_link} {{\n    AdvSendAdvert on;\n    AdvOtherConfigFlag on;\n'
                              '    MinRtrAdvInterval 3;\n    MaxRtrAdvInterval 5;\n'
                              f'    AdvDefaultLifetime 30;\n    AdvLinkMTU {wan_mtu};\n}};\n')
            return (
                spawn(nsargs(ac, 'tcpdump', '--immediate-mode', '-U', '-n', '-i', provider_link, '-s', '256',
                             '-w', str(output / ('ipv6-' + label + '.pcap')), 'ip6'), 'ipv6-' + label),
                spawn(nsargs(ac, 'env', 'KEA_PIDFILE_DIR=' + str(output), 'KEA_LOCKFILE_DIR=' + str(output),
                             'kea-dhcp6', '-c', str(dhcp)), 'dhcp6-' + label),
                spawn(nsargs(ac, 'radvd', '-n', '-m', 'stderr', '-C', str(router), '-p',
                             str(output / ('ra-' + label + '.pid'))), 'ra-' + label),
            )

        def verify_ipv6(prefix, udp6_probe):
            status = f'ubus call network.interface.{wan6_interface} status 2>/dev/null'
            addresses = shlex.quote('@["ipv6-prefix"][0].address')
            masks = shlex.quote('@["ipv6-prefix"][0].mask')
            expected = (f'[ "$({status} | jsonfilter -e {addresses})" = {prefix.network_address} ] && '
                        f'[ "$({status} | jsonfilter -e {masks})" = {prefix.prefixlen} ]')
            vm.run(f'for i in $(seq 1 60); do {expected} && break; sleep 1; done; {expected}', timeout=80)
            vm.run(f'ubus call network.interface.{wan6_interface} status; ubus call network.interface.lan status; '
                   'ip -6 route show table all')
            check('Target odhcp6c obtains the delegated prefix', True, prefix=str(prefix))

            def lan_addresses():
                result = json.loads(ns(client, 'ip', '-j', '-6', 'addr', 'show',
                                       'dev', 'client0', 'scope', 'global'))
                return [address['local'] for link in result for address in link['addr_info']
                        if not address.get('tentative') and address.get('preferred_life_time', 0) > 0]

            def delegated_addresses():
                return [address for address in lan_addresses() if ipaddress.IPv6Address(address) in prefix]

            def ra_default():
                return ns(client, 'ip', '-6', 'route', 'show', 'default', 'dev', 'client0', 'proto', 'ra').strip()

            wait_for(lambda: delegated_addresses() and ra_default(), seconds=45)
            check('LAN client obtains a delegated SLAAC address and RA default route', True,
                  prefix=str(prefix), addresses=delegated_addresses(), default_route=ra_default())
            probe = ns(client, sys.executable, '-c', udp6_probe).strip()
            source, payload = probe.rsplit(':', 1)
            check('IPv6 UDP round trip preserves the delegated LAN source',
                  payload == 'hg1' and source in delegated_addresses(), prefix=str(prefix), source=source)
            reply = ns(client, 'ping', '-6', '-c', '1', '-W', '3', '-M', 'do', '-s', str(wan_mtu - 48), ipv6_peer)
            check(f'{wan_mtu}-byte IPv6 packet crosses the routed WAN', ', 0% packet loss' in reply, prefix=str(prefix))

            return source

        def check_inbound_ipv6(address):
            listener_code = """import socket, sys
sock = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)
sock.bind((sys.argv[1], 18262))
sock.listen(5)
print('ready', flush=True)
while True:
    conn, peer = sock.accept()
    with conn:
        conn.settimeout(3)
        conn.sendall(peer[0].encode() + b'|' + conn.recv(512))
"""
            probe_code = """import socket, sys
with socket.socket(socket.AF_INET6, socket.SOCK_STREAM) as sock:
    sock.settimeout(3)
    sock.bind((sys.argv[2], 0))
    try:
        sock.connect((sys.argv[1], 18262))
    except ConnectionRefusedError:
        print('refused')
    except socket.timeout:
        print('timeout')
    else:
        sock.sendall(b'ipv6-inbound-probe')
        print(sock.recv(512).decode())
"""
            listener = spawn(nsargs(client, sys.executable, '-u', '-c', listener_code, address),
                             'delegated-lan-listener')
            wait_for(lambda: 'ready' in (output/'delegated-lan-listener.log').read_text())

            def probe():
                return ns(ac, sys.executable, '-c', probe_code, address, ipv6_peer).strip()

            denied = probe()
            check('A new inbound IPv6 TCP flow on the delegated LAN address is blocked by default',
                  denied in ('refused', 'timeout'), target=address, result=denied)
            rule = ['set firewall.ipv6test=rule', 'set firewall.ipv6test.name=IPv6-lab-service',
                    'set firewall.ipv6test.family=ipv6', 'set firewall.ipv6test.src=wan',
                    'set firewall.ipv6test.dest=lan', 'set firewall.ipv6test.proto=tcp',
                    'set firewall.ipv6test.src_ip=' + ipv6_peer, 'set firewall.ipv6test.dest_ip=' + address,
                    'set firewall.ipv6test.dest_port=18262', 'set firewall.ipv6test.target=ACCEPT', 'commit firewall']
            vm.run("set -e; printf '%s\\n' " + ' '.join(map(shlex.quote, rule)) +
                   " | uci batch; /etc/init.d/firewall reload", timeout=90)
            received = probe()
            check('A narrow WAN-to-LAN rule reaches the delegated host and preserves the provider source',
                  received == ipv6_peer + '|ipv6-inbound-probe', target=address, response=received)
            vm.run('set -e; uci delete firewall.ipv6test; uci commit firewall; /etc/init.d/firewall reload',
                   timeout=90)
            denied = probe()
            check('Removing the IPv6 allowance blocks a fresh inbound flow',
                  denied in ('refused', 'timeout') and listener.poll() is None, target=address, result=denied)
            listener.terminate()
            listener.wait(timeout=5)

        def check_pd_capture(label, prefix, address):
            capture = output / ('ipv6-' + label + '.pcap')

            def packets(expression):
                return run('tcpdump', '-nnvv', '-r', str(capture), expression).splitlines()

            replies = packets('ip6 and udp src port 547 and udp dst port 546')
            check('Provider capture contains the DHCPv6 Reply granting the ' + label + ' prefix',
                  any('dhcp6 reply' in row and 'IA_PD-prefix ' + str(prefix) + ' ' in row for row in replies),
                  prefix=str(prefix))
            upstream = packets(f'ip6 and src host {address} and dst host {ipv6_peer} and udp dst port 9999')
            downstream = packets(f'ip6 and dst host {address} and src host {ipv6_peer} and udp src port 9999')
            check('Provider capture sees both directions of the ' + label + ' delegated client flow',
                  upstream and downstream, upstream_packets=len(upstream), downstream_packets=len(downstream),
                  client=address)


        wait_wan('198.51.100.42')
        if ipoe_ipv6:
            check('Target netifd obtains an IPv4 lease on routed VLAN 20', True)
            report['ipv6_scope'] = 'Tagged IPoE DHCPv4 and DHCPv6 PD with direct bridging on VLAN 400'
        else:
            check(f'Target netifd and pppd establish PPPoE over VLAN {access_vid}', True)
        if ipv6:
            if pppoe_ipv6:
                report['ipv6_scope'] = 'PPP IPv6CP, DHCPv6 PD, LAN SLAAC and routed IPv6 across redial'
                if pppoe_ipv6_bridge:
                    report['ipv6_scope'] += ', selective inbound TCP and direct VLAN 400 across WAN loss'
            initial_prefix = ipaddress.IPv6Network('2001:db8:4200::/56')
            ipv6_services = start_ipv6_provider(initial_prefix, 'initial')
        hook = output/'lease.sh'
        hook.write_text('#!/bin/sh\n[ "$1" = bound ] || exit 0\nprintf "%s %s %s\\n" "$ip" "$subnet" "$router" > '+shlex.quote(str(output/'lease'))+'\n')
        hook.chmod(0o700)
        ns(client, 'timeout', '20', 'busybox', 'udhcpc', '-i', 'client0', '-s', str(hook), '-n', '-q', '-t', '6')
        lease = (output/'lease').read_text().strip()
        check('Target dnsmasq supplies LAN DHCP address and gateway', lease == '192.0.2.100 255.255.255.0 192.0.2.1', lease=lease)
        ns(client, 'ip', 'addr', 'add', '192.0.2.100/24', 'dev', 'client0')
        ns(client, 'ip', 'route', 'add', 'default', 'via', '192.0.2.1')
        check('LAN ICMP routes through the target WAN', ', 0% packet loss' in ns(client, 'ping', '-c', '2', '-W', '3', '203.0.113.8'))
        check(f'{wan_mtu}-byte IPv4 packet crosses the routed WAN', ', 0% packet loss' in
              ns(client, 'ping', '-c', '1', '-W', '3', '-M', 'do', '-s', str(wan_mtu - 28), '203.0.113.8'))
        udp_server = "import socket\ns=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);s.bind(('203.0.113.8',9999))\nwhile True:\n data,peer=s.recvfrom(4096);s.sendto(peer[0].encode()+b':'+data,peer)\n"
        spawn(nsargs(ac, sys.executable, '-u', '-c', udp_server), 'udp-server')
        time.sleep(.2)
        udp_probe = "import socket;s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);s.settimeout(8);s.sendto(b'hg1',('203.0.113.8',9999));print(s.recv(4096).decode())"
        check('UDP reply proves target NAT uses the WAN address', ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.42:hg1')
        tcp_server = """import socket
s=socket.socket();s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1);s.bind(('203.0.113.8',9998));s.listen(1)
c,peer=s.accept();data=b''
while len(data)<131072:
 part=c.recv(65536)
 if not part:break
 data+=part
c.sendall(peer[0].encode()+b'\\n'+data);c.close()
"""
        tcp = spawn(nsargs(ac, sys.executable, '-u', '-c', tcp_server), 'tcp-server')
        time.sleep(.2)
        tcp_probe = """import socket
s=socket.create_connection(('203.0.113.8',9998),15);payload=b'HG1!'*32768;s.sendall(payload);data=b''
while True:
 part=s.recv(65536)
 if not part:break
 data+=part
peer,echo=data.split(b'\\n',1);assert echo==payload;print(peer.decode(),len(echo))
"""
        check('TCP transfers 128 KiB each way through target NAT', ns(client, sys.executable, '-c', tcp_probe).strip() == '198.51.100.42 131072')
        tcp.wait(timeout=5)
        if named_qinq:
            vm.run('set -e; test "$(/usr/libexec/hg1-wan-device.uc vid)" = 400; '
                   "ip -d link show operator | grep -q 'vlan protocol 802.1ad id 400'; "
                   "ip -d link show customer | grep -q 'vlan protocol 802.1Q id 20'; "
                   "cp /proc/net/pppoe /tmp/ppp-session; grep -q customer /tmp/ppp-session; "
                   "cp /sys/class/net/pppoe-wan/ifindex /tmp/ppp-ifindex; "
                   "hg1-vlan snapshot /tmp/running-batch")
            bridge_packets('named-qinq')
            reject_outer_bridge()
            vm.run("set -e; "
                   "hg1-vlan snapshot /tmp/verified-batch; cmp /tmp/running-batch /tmp/verified-batch; "
                   "cmp /proc/net/pppoe /tmp/ppp-session; "
                   "cmp /sys/class/net/pppoe-wan/ifindex /tmp/ppp-ifindex")
            check('Overlapping outer VID is refused before a network or tc plan is emitted', True)
            check('The established QinQ PPPoE session still forwards NAT after the rejected change',
                  ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.42:hg1')
            bridge_packets('named-qinq-after-refusal')
            capture.send_signal(signal.SIGINT)
            capture.wait(timeout=6)
            # Inspect absolute Ethernet offsets in the original interface capture.
            # This checks both the TPIDs and the VID fields from the actual frames.
            tagged = ('ether[12:2] = 0x88a8 and (ether[14:2] & 4095) = 400 and '
                      'ether[16:2] = 0x8100 and (ether[18:2] & 4095) = 20')
            def wire_packets(extra):
                return run('tcpdump', '-nn', '-e', '-r', str(output/'qinq-provider.pcap'),
                           tagged + ' and ' + extra).splitlines()
            for label, expr in [('PADI', 'ether[20:2] = 0x8863 and ether[23] = 0x09'),
                                ('PADS', 'ether[20:2] = 0x8863 and ether[23] = 0x65'),
                                ('upstream IPv4', 'ether[20:2] = 0x8864 and ether[28:2] = 0x0021 and ether src 52:54:00:12:34:02'),
                                ('downstream IPv4', 'ether[20:2] = 0x8864 and ether[28:2] = 0x0021 and ether dst 52:54:00:12:34:02')]:
                count = len(wire_packets(expr))
                check('Provider capture contains QinQ ' + label, count > 0, frames=count)
            report['status'] = 'PASS'
            return
        if ipv6:
            udp6_probe = udp_probe.replace('AF_INET', 'AF_INET6').replace('203.0.113.8', ipv6_peer)
            udp6_server = udp_server.replace('AF_INET', 'AF_INET6').replace('203.0.113.8', ipv6_peer)
            spawn(nsargs(ac, sys.executable, '-u', '-c', udp6_server), 'udp6-server')
            initial_client = verify_ipv6(initial_prefix, udp6_probe)
            if pppoe_ipv6_bridge:
                bridge_packets('pppoe-initial')
                check_inbound_ipv6(initial_client)
        if ipoe_ipv6:
            bridge_packets('ipoe-active')
            wan_down = ('test "$(ubus call network.interface.wan6 status | jsonfilter -e @.up)" = false && '
                        'test -z "$(ip -4 route show default)" && '
                        'test -z "$(ip -6 route show default)"')
            vm.run(f'set -e; ifdown wan; for i in $(seq 1 20); do {wan_down} && break; sleep 1; done; '
                   f'{wan_down}', timeout=36)
            check('Taking the routed WAN down withdraws both address families', True)
            bridge_packets('ipoe-wan-down')
            for process in (ac_server, *ipv6_services):
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=5)
            ns(ac, 'ip', '-6', 'route', 'del', str(initial_prefix), 'dev', access_device)
            dhcp_server(20, '198.51.100.43', '198.51.100.1')
            vm.run('ifup wan')
            wait_wan('198.51.100.43')
            new_prefix = ipaddress.IPv6Network('2001:db8:4300::/56')
            start_ipv6_provider(new_prefix, 'renewed')
            bridge_packets('ipoe-renewed')
            check('IPv4 NAT uses the renewed WAN lease with direct bridging active',
                  ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.43:hg1')
            verify_ipv6(new_prefix, udp6_probe)
            vm.reboot_to_exit()
            check('No guest panic or OOM during dual-stack IPoE test', not any(
                marker in vm.output for marker in (b'Kernel panic', b'Out of memory:', b'oom-kill:')))
            report['status'] = 'PASS'
            return
        ac_server.terminate()
        ac_server.wait(timeout=5)
        # PID namespace contains only this lab. Never pkill in the host namespace.
        stopped = sp.run(['pkill', '-x', 'pppd'], stdout=sp.PIPE, stderr=sp.PIPE)
        if stopped.returncode not in (0, 1):
            raise RuntimeError('Could not stop the lab PPP server')
        if pppoe_ipv6:
            for process in ipv6_services:
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=5)
        if pppoe_ipv6_bridge:
            check_pd_capture('initial', initial_prefix, initial_client)
            absent = 'test ! -e /sys/class/net/pppoe-wan && ! ip -6 route show default | grep -q pppoe-wan'
            vm.run(f'for i in $(seq 1 35); do ( {absent} ) && break; sleep 1; done; {absent}', timeout=50)
            check('A concentrator outage removes the PPP interface and its IPv6 default route', True)
            bridge_packets('pppoe-outage')
        ac_server = server('198.51.100.43')
        wait_wan('198.51.100.43')
        check('Target PPPoE reconnects after server loss with a new address', True)
        check('New sessions use the new NAT address after reconnect', ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.43:hg1')

        if pppoe_ipv6:
            new_prefix = ipaddress.IPv6Network('2001:db8:4300::/56')
            redial_services = start_ipv6_provider(new_prefix, 'redial')
            redial_client = verify_ipv6(new_prefix, udp6_probe)
            if pppoe_ipv6_bridge:
                bridge_packets('pppoe-renumbered')
                redial_services[0].send_signal(signal.SIGINT)
                redial_services[0].wait(timeout=6)
                check_pd_capture('redial', new_prefix, redial_client)
            apply_uci = 'hg1-network plan > /tmp/hg1-policy; uci batch < /tmp/hg1-policy'
            vm.run('set -e; uci set dhcp.lan.ra=hybrid; uci set dhcp.lan.ndp=relay; '
                   'uci set dhcp.lan.dhcpv6=relay; uci commit dhcp; '
                   'uci set network.wan.ipv6=0; uci commit network; ' + apply_uci)
            vm.run('set -e; ' + apply_uci + '; '
                   'for option in ra ndp dhcpv6; do test "$(uci get dhcp.lan.$option)" = disabled; done; '
                   'test "$(uci get network.wan.ipv6)" = 0')
            vm.run('set -e; uci set network.wan.ipv6=auto; uci commit network; ' + apply_uci + '; '
                   'test "$(uci get dhcp.lan.ra)" = hybrid; test "$(uci get dhcp.lan.ndp)" = relay; '
                   'test "$(uci get dhcp.lan.dhcpv6)" = relay; test "$(uci get network.wan.ipv6)" = auto; '
                   '! uci -q get hg1.ipv6_saved')
            check('IPv6 preference restores custom LAN policy after repeated disable', True)
            vm.reboot_to_exit()
            check('No guest panic or OOM during dual-stack PPPoE test', not any(
                marker in vm.output for marker in (b'Kernel panic', b'Out of memory:', b'oom-kill:')))
            report['status'] = 'PASS'
            return

        if gateway_services or gateway_dhcp:
            report['policy_scope'] = ('Concurrent PPPoE, dedicated voice routing and split VLAN IPTV '
                                      'using the installed planner, netifd, firewall4, tc and omcproxy.')
            report['service_address_method'] = 'dhcp' if gateway_dhcp else 'static'
            provider_ports = ((40, '198.18.40.1/24'), (60, '198.18.60.1/24'), (70, '198.18.70.1/24'))
            for vid, address in provider_ports:
                name = 'ac0.' + str(vid)
                ns(ac, 'ip', 'link', 'add', 'link', 'ac0', 'name', name, 'type', 'vlan', 'id', str(vid))
                ns(ac, 'ip', 'addr', 'add', address, 'dev', name)
                ns(ac, 'ip', 'link', 'set', name, 'up')
            ns(ac, 'ip', 'addr', 'add', '198.18.41.8/32', 'dev', 'lo')
            voice_server = udp_server.replace('203.0.113.8', '198.18.41.8')
            voice_probe = udp_probe.replace('203.0.113.8', '198.18.41.8')
            spawn(nsargs(ac, sys.executable, '-u', '-c', voice_server), 'voice-udp-server')

            service_config = [
                'set hg1_services.voice.enabled=1', 'set hg1_services.voice.vid=40',
                'add_list hg1_services.voice.route=198.18.41.8/32',
                'set hg1_services.iptv.enabled=1', 'set hg1_services.iptv.membership_vid=60',
                'set hg1_services.iptv.data_vid=70',
            ]
            if gateway_dhcp:
                voice_dhcp = dhcp_server(40, '198.18.40.2', '198.18.40.1')
                iptv_dhcp = dhcp_server(60, '198.18.60.2', '198.18.60.1')
                service_config += ['set hg1_services.voice.proto=dhcp', 'set hg1_services.iptv.proto=dhcp']
            else:
                service_config += ['set hg1_services.voice.proto=static', 'set hg1_services.voice.address=198.18.40.2/24',
                                   'set hg1_services.voice.gateway=198.18.40.1', 'set hg1_services.iptv.proto=static',
                                   'set hg1_services.iptv.address=198.18.60.2/24']
            service_config += ['commit hg1_services']
            vm.run("printf '%s\\n' " + ' '.join(shlex.quote(line) for line in service_config) + ' | uci batch')
            vm.run('set -e; /etc/init.d/network stop; hg1-network plan > /tmp/hg1-policy; '
                   'uci batch < /tmp/hg1-policy; /etc/init.d/network start; /etc/init.d/firewall restart',
                   timeout=180)
            wait_wan('198.51.100.43')

            def wait_voice(gateway):
                route = f'via {gateway} dev gpon0.40'
                command = f"ip -4 route get 198.18.41.8 | grep -Fq '{route}'"
                vm.run(f'for i in $(seq 1 25); do {command} && break; sleep 1; done; {command} && '
                       "ip -4 route get 203.0.113.8 | grep -q 'dev pppoe-wan'", timeout=43)

            def wait_iptv(address):
                command = (f"ip -4 addr show dev br-hg1-iptv | grep -Fq '{address}/' && "
                           "grep -q 'br-hg1-iptv' /proc/net/ip_mr_vif && "
                           "tc filter show dev gpon0.70 ingress | grep -Fq 'br-hg1-iptv'")
                vm.run(f'for i in $(seq 1 30); do {command} && break; sleep 1; done; {command}', timeout=48)

            wait_voice('198.18.40.1')
            check('PPPoE and the voice service route concurrent LAN traffic on separate VLANs',
                  ns(client, sys.executable, '-c', voice_probe).strip() == '198.18.40.2:hg1' and
                  ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.43:hg1')
            wait_iptv('198.18.60.2')
            check('Netifd starts the real proxy and binds the multicast ingress filter', True)
            for vid in (60, 70):
                spawn(nsargs(ac, 'tcpdump', '-l', '-n', '-vv', '-i', 'ac0.'+str(vid), 'igmp'),
                      'iptv-igmp-'+str(vid))
            membership_log, data_log = (output/f'iptv-igmp-{vid}.log' for vid in (60, 70))
            wait_for(lambda: all('listening on' in path.read_text() for path in (membership_log, data_log)))

            def multicast(group, address):
                label = 'iptv-client-'+group
                log = output/(label+'.log')
                receiver = """import socket,sys
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
s.bind(('',9987))
s.setsockopt(socket.IPPROTO_IP,socket.IP_ADD_MEMBERSHIP,socket.inet_aton(sys.argv[1])+socket.inet_aton('192.0.2.100'))
s.settimeout(35)
print('joined',flush=True)
data,src=s.recvfrom(1024)
print(src[0]+':'+data.decode(),flush=True)
"""
                decoder = spawn(nsargs(client, sys.executable, '-u', '-c', receiver, group), label)
                wait_for(lambda: 'joined' in log.read_text())
                try:
                    wait_for(lambda: any(address+' > ' in line and group in line
                                         for line in membership_log.read_text().splitlines()), seconds=25)
                except RuntimeError as error:
                    raise AssertionError(f'No IGMP membership for {group} from {address} on VLAN 60') from error
                check('Upstream IGMP report appears on membership VLAN 60 and stays off data VLAN 70',
                      group not in data_log.read_text(), group=group, upstream=address)
                sender = """import socket,sys,time
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
s.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_IF,socket.inet_aton('198.18.70.1'))
s.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_TTL,8)
for i in range(16):
    s.sendto(b'iptv-vlan-70',(sys.argv[1],9987))
    time.sleep(.15)
"""
                ns(ac, sys.executable, '-c', sender, group)
                check('Multicast from data VLAN 70 is routed to the subscribed untagged LAN client',
                      decoder.wait(timeout=8) == 0 and '198.18.70.1:iptv-vlan-70' in log.read_text(), group=group)
                vm.run(f"ip -4 mroute show | grep -F '{group}' && tc -s filter show dev gpon0.70 ingress")

            multicast('239.76.54.31', '198.18.60.2')
            vm.run('ifdown hg1_voice; for i in $(seq 1 25); do '
                   'ip -4 route get 198.18.41.8 >/dev/null 2>&1 || break; sleep 1; done; '
                   '! ip -4 route get 198.18.41.8 >/dev/null 2>&1', timeout=42)
            check('Voice withdrawal keeps those destinations off the Internet uplink',
                  ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.43:hg1')
            if gateway_dhcp:
                # The proxy can remove its VIF before netifd finishes
                # unregistering the bridge and its live tc redirect target.
                stopped = ("! grep -q 'br-hg1-iptv' /proc/net/ip_mr_vif && "
                           "tc filter show dev gpon0.70 ingress > /tmp/hg1-iptv-down && "
                           "! grep -Fq 'br-hg1-iptv' /tmp/hg1-iptv-down")
                vm.run(f"ifdown hg1_iptv; for i in $(seq 1 25); do "
                       f"{stopped} && break; sleep 1; done; {stopped}", timeout=42)
                check('Taking the IPTV membership interface down removes its proxy and data redirect', True)
                for process in voice_dhcp, iptv_dhcp:
                    process.terminate()
                    process.wait(timeout=5)
                ns(ac, 'ip', 'addr', 'add', '198.18.40.9/24', 'dev', 'ac0.40')
                dhcp_server(40, '198.18.40.3', '198.18.40.9')
                dhcp_server(60, '198.18.60.3', '198.18.60.1')
                vm.run('ifup hg1_voice && ifup hg1_iptv')
                wait_voice('198.18.40.9')
                check('A new voice lease changes its source and gateway with PPPoE still up',
                      ns(client, sys.executable, '-c', voice_probe).strip() == '198.18.40.3:hg1' and
                      ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.43:hg1')
                wait_iptv('198.18.60.3')
                check('A new IPTV lease restores the proxy and multicast data redirect', True)
                for group in ('239.255.54.31', '239.192.54.32'):
                    multicast(group, '198.18.60.3')

                vm.run('uci add_list hg1.main.bridge_vlan=400; uci commit hg1')
                apply_router_policy()
                wait_wan('198.51.100.43')
                wait_voice('198.18.40.9')
                wait_iptv('198.18.60.3')
                vm.run("ip -o link show dev gpon0 | grep -q PROMISC && ip -o link show dev eth0 | grep -q PROMISC")
                bridge_packets('direct-bridge')
                check('PPPoE and routed voice still forward while the selected VLAN is bridged',
                      ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.43:hg1' and
                      ns(client, sys.executable, '-c', voice_probe).strip() == '198.18.40.3:hg1')
                multicast('239.255.54.33', '198.18.60.3')

                for vid in (20, 40, 60, 70):
                    vm.run(f'uci add_list hg1.main.bridge_vlan={vid}; '
                           f'! hg1-vlan render >/tmp/hg1-conflict-batch 2>/tmp/hg1-conflict && '
                           f'test ! -s /tmp/hg1-conflict-batch && grep -q "VLAN {vid} is already assigned" /tmp/hg1-conflict && '
                           'uci revert hg1')
                check('A routed Internet, voice, membership or multicast data VLAN cannot also bridge', True)

                config = []
                for name, direction, before, after in (('from_pon', 'downstream', 801, 400), ('to_pon', 'upstream', 400, 801)):
                    prefix = f'hg1.{name}'
                    config += [f'set {prefix}=vlan_rule', f'set {prefix}.direction={direction}',
                               f'set {prefix}.depth=1', f'set {prefix}.outer_vid={before}',
                               f'set {prefix}.operation=retag_outer', f'set {prefix}.new_vid={after}']
                config += ['commit hg1']
                vm.run("printf '%s\\n' " + ' '.join(shlex.quote(line) for line in config) + ' | uci batch')
                vm.run('hg1-vlan render >/tmp/hg1-service-vlans && hg1-vlan apply /tmp/hg1-service-vlans')
                bridge_packets('translated-bridge', translated=True)

                vm.run('set -e; uci set network.wan.proto=none; uci commit network; '
                       'uci set hg1_services.voice.enabled=0; uci set hg1_services.iptv.enabled=0; uci commit hg1_services; '
                       'uci delete hg1.from_pon; uci delete hg1.to_pon; uci commit hg1')
                apply_router_policy()
                vm.run('test ! -e /sys/class/net/pppoe-wan && ! uci -q get network.hg1_voice && '
                       "! uci -q get network.hg1_iptv && ip -o link show dev gpon0 | grep -q 'UP' ")
                bridge_packets('bridge-only')
                check('Direct bridging works with Internet, voice and IPTV termination disabled',
                      '0% packet loss' in ns(client, 'ping', '-c', '1', '-W', '3', '192.0.2.1'))
                vm.run('set -e; tc chain add dev gpon0 ingress chain 19; tc chain add dev eth0 ingress chain 19; '
                       'uci delete hg1.main.bridge_vlan; uci commit hg1; '
                       'hg1-vlan render >/tmp/hg1-service-vlans; hg1-vlan apply /tmp/hg1-service-vlans; '
                       'for dev in gpon0 eth0; do chains=$(tc -j chain show dev "$dev" ingress); '
                       'printf "%s" "$chains" | jsonfilter -e "@[*].chain" | grep -qx 19; '
                       '! printf "%s" "$chains" | jsonfilter -e "@[*].chain" | grep -Ex "409[34]"; done')
                bridge_packets('bridge-removed', enabled=False)
            vm.reboot_to_exit()
            check('No guest panic or OOM', not any(s in vm.output for s in
                                                  (b'Kernel panic', b'Out of memory:', b'oom-kill:')))
            report['status'] = 'PASS'
            return

        if half_bridge:
            report['policy_scope'] = ('Exact installed half bridge hotplug, DHCP and nftables lifecycle. '
                                      'The lab applies the generated policy while the ASIC gate is absent.')
            mac = re.search(r'link/ether ([0-9a-f:]{17})',
                            ns(client, 'ip', '-o', 'link', 'show', 'dev', 'client0')).group(1)
            config = [
                'set hg1.main.mode=router', 'commit hg1', 'set network.wan.proto=pppoe_half',
                'set network.wan.half_bridge_mac=' + mac, 'set network.wan.ipv6=1', 'commit network',
                'set firewall.lab_port_forward=redirect', 'set firewall.lab_port_forward.src=wan',
                'set firewall.lab_port_forward.src_dport=9950', 'set firewall.lab_port_forward.dest=lan',
                'set firewall.lab_port_forward.dest_ip=192.0.2.100',
                'set firewall.lab_port_forward.dest_port=9950', 'set firewall.lab_port_forward.proto=udp',
                'set firewall.lab_port_forward.target=DNAT', 'commit firewall',
            ]
            vm.run("printf '%s\\n' " + ' '.join(shlex.quote(line) for line in config) + ' | uci batch')

            def apply_half_plan():
                vm.run('set -e; /etc/init.d/network stop; '
                       'hg1-network plan > /tmp/hg1-policy; uci batch < /tmp/hg1-policy; '
                       '/etc/init.d/firewall restart; /etc/init.d/dnsmasq restart; '
                       '/etc/init.d/odhcpd restart; /etc/init.d/network start', timeout=170)

            def wait_half(address):
                expected = shlex.quote('{"state":"active","address":"' + address + '"}')
                test = 'test "$(hg1-half-bridge status)" = ' + expected
                vm.run(f'for i in $(seq 1 40); do {test} && break; sleep 1; done; {test}', timeout=60)
                vm.run(f'ip -4 route show exact {address}/32; nft list chain inet fw4 hg1_half_bridge; '
                       'logread | grep -E "hg1-half-bridge|DHCPACK" | tail -n 12')

            apply_half_plan()
            wait_wan('198.51.100.43')
            wait_half('198.51.100.43')
            check('Installed WAN hotplug opens the current half bridge path', True)
            ns(client, 'ip', '-4', 'addr', 'flush', 'dev', 'client0', 'scope', 'global')
            ns(client, 'ip', 'link', 'set', 'client0', 'address', '02:aa:bb:cc:dd:ee')
            (output/'lease').unlink()
            unselected = sp.run(nsargs(client, 'timeout', '10', 'busybox', 'udhcpc', '-i', 'client0',
                                       '-n', '-q', '-t', '3', '-T', '1', '-s', str(hook)),
                                stdout=sp.PIPE, stderr=sp.PIPE, timeout=13)
            check('An unselected Ethernet MAC cannot obtain the half bridge lease',
                  unselected.returncode != 0 and not (output/'lease').exists())
            ns(client, 'ip', 'link', 'set', 'client0', 'address', mac)

            lease_path = output/'half-lease'
            half_hook = output/'half-lease.sh'
            half_hook.write_text("""#!/bin/sh
set -eu
case "$1" in
  deconfig)
    ip -4 addr flush dev "$interface" scope global
    ;;
  bound|renew)
    test "$subnet" = 255.255.255.255
    set -- $staticroutes
    test "$#" = 4 && test "$2" = 0.0.0.0 && test "$3" = 0.0.0.0/0
    ip -4 addr flush dev "$interface" scope global
    ip -4 addr add "$ip/32" dev "$interface"
    ip -4 route replace "$1" dev "$interface" scope link
    ip -4 route replace "$3" via "$4" dev "$interface"
    printf '%s %s %s\\n' "$ip" "$subnet" "$staticroutes" > """ + shlex.quote(str(lease_path)) + '\n    ;;\nesac\n')
            half_hook.chmod(0o700)
            lease_client = spawn(nsargs(client, 'busybox', 'udhcpc', '-f', '-i', 'client0',
                                        '-t', '8', '-T', '2', '-O', '121', '-s', str(half_hook)),
                                 'half-lease-client')

            def lease_is(address):
                return lease_path.is_file() and lease_path.read_text().strip() == (
                    address + ' 255.255.255.255 192.0.2.1/32 0.0.0.0 0.0.0.0/0 192.0.2.1')

            wait_for(lambda: lease_is('198.51.100.43'), seconds=32)
            check('Client receives PPP IPv4 and classless routes from the installed DHCP service', True)
            vm.run(f'ip -4 neigh show to 198.51.100.43 dev br-lan | grep -Fq "lladdr {mac} PERMANENT"')
            check('The DHCP reply preserves the permanent neighbor for the selected client', True)
            check('Selected MAC exchanges traffic using the negotiated IPv4 address',
                  ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.43:hg1')
            client_server = udp_server.replace('203.0.113.8', '0.0.0.0').replace('9999', '9950')
            spawn(nsargs(client, sys.executable, '-u', '-c', client_server), 'half-client-server')
            inbound = udp_probe.replace('203.0.113.8', '198.51.100.43').replace('9999', '9950')
            inbound = inbound.replace('s.settimeout(8);', 's.settimeout(8);s.bind(("203.0.113.8",0));')
            check('New inbound traffic reaches the selected client despite a saved router DNAT rule',
                  ns(ac, sys.executable, '-c', inbound).strip() == '203.0.113.8:hg1')
            vm.run("fw4 reload && nft list chain inet fw4 hg1_half_bridge | grep -q 'ip daddr 198.51.100.43' "
                   "&& nft list chain inet fw4 srcnat | grep -q 'oifname \"pppoe-wan\" return'")
            check('Firewall reload retains the owned address and NAT exemption',
                  ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.43:hg1')

            vm.run('ifdown wan; '
                   'for i in $(seq 1 40); do test ! -e /var/run/hg1-half-bridge/session && break; sleep 1; done; '
                   'test ! -e /var/run/hg1-half-bridge/session && '
                   'test ! -e /var/run/hg1-half-bridge/dnsmasq.pid && '
                   'test -z "$(ip -4 route show exact 198.51.100.43/32)" && '
                   '! nft list chain inet fw4 hg1_half_bridge | grep -q "accept"', timeout=65)
            check('Real WAN down event removes the route, firewall owner and DHCP process', True)
            ac_server.terminate()
            ac_server.wait(timeout=5)
            ac_server = server('198.51.100.44')
            vm.run('ifup wan')
            wait_wan('198.51.100.44')
            wait_half('198.51.100.44')
            lease_client.send_signal(signal.SIGUSR1)
            wait_for(lambda: lease_is('198.51.100.44'), seconds=32)
            check('The same DHCP client renews to the new PPP address after reconnection',
                  ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.44:hg1')
            vm.run('test -z "$(ip -4 route show exact 198.51.100.43/32)"')
            lease_client.terminate()
            lease_client.wait(timeout=5)
            vm.run('hg1-half-bridge stop; test -n "$(ip -4 route show table local exact 198.51.100.44/32)"')
            vm.run('uci set network.wan.proto=pppoe; uci commit network')
            apply_half_plan()
            wait_wan('198.51.100.44')
            ns(client, 'ip', '-4', 'addr', 'flush', 'dev', 'client0', 'scope', 'global')
            (output/'lease').unlink(missing_ok=True)
            ns(client, 'timeout', '20', 'busybox', 'udhcpc', '-i', 'client0', '-s', str(hook), '-n', '-q', '-t', '6')
            check('Returning to router mode restores its DHCP pool and removes the half bridge rules',
                  (output/'lease').read_text().strip() == '192.0.2.100 255.255.255.0 192.0.2.1')
            vm.run('! nft list chain inet fw4 hg1_half_bridge')
            ns(client, 'ip', 'addr', 'add', '192.0.2.100/24', 'dev', 'client0')
            ns(client, 'ip', 'route', 'replace', 'default', 'via', '192.0.2.1')
            check('Router NAT forwards traffic after retiring the half bridge',
                  ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.44:hg1')
            vm.reboot_to_exit()
            check('No guest panic or OOM', not any(s in vm.output for s in
                                                  (b'Kernel panic', b'Out of memory:', b'oom-kill:')))
            report['status'] = 'PASS'
            return

        vm.run('uci set hg1.main.mode=passthrough; uci commit hg1; /usr/sbin/hg1-network plan > /tmp/hg1-policy; '
               'uci batch < /tmp/hg1-policy; /etc/init.d/network restart; /etc/init.d/firewall restart; '
               '/etc/init.d/dnsmasq restart; /etc/init.d/odhcpd restart', timeout=180)
        vm.run('for i in $(seq 1 30); do test -e /sys/class/net/br-lan/brif/gpon0 && break; sleep 1; done; '
               'test -e /sys/class/net/br-lan/brif/gpon0 && test -e /sys/class/net/br-lan/brif/eth0')
        check('Passthrough policy joins both ports and disables DHCP/WAN',
              'HG1_POLICY_OK' in vm.run("test \"$(uci get network.wan.auto)\" = 0 && test \"$(uci get dhcp.lan.ignore)\" = 1 && echo HG1_POLICY_OK"))
        # Execute the exact generic VLAN retirement helper from the installed
        # policy; the RTL-specific mode gate remains unmodified and untested.
        vm.run("ip -d link show; sed -n '/^retire_wan_vlan() {$/,/^}$/p' /usr/sbin/hg1-network > /tmp/hg1-retire; . /tmp/hg1-retire; retire_wan_vlan")
        vm.run('test ! -e /sys/class/net/gpon0.20 && test "$(uci get network.wan.device)" = gpon0.20')
        check('Passthrough removes the old VLAN device while preserving saved WAN settings', True)
        ns(ac, 'ip', 'addr', 'add', '192.0.2.2/24', 'dev', 'ac0')
        check('Management positive control is reachable before guard installation', '0% packet loss' in ns(ac, 'ping', '-c', '1', '-W', '3', '192.0.2.1'))
        # Use the exact rules shipped in the actual rootfs, without replacing them
        # with a simplified host model. The program's ASIC gate remains intact.
        vm.run("sed -n '/^add table bridge hg1_guard$/,/^EOF$/p' /usr/sbin/hg1-network | sed '$d' > /tmp/hg1-guard; nft -f /tmp/hg1-guard; nft -f /tmp/hg1-guard")
        blocked = sp.run(nsargs(ac, 'ping', '-c', '1', '-W', '2', '192.0.2.1'), stdout=sp.PIPE, stderr=sp.PIPE)
        check('Actual nft bridge guard blocks upstream management access', blocked.returncode != 0)
        check('Ethernet management remains reachable with guard active', '0% packet loss' in ns(client, 'ping', '-c', '1', '-W', '3', '192.0.2.1'))
        vm.run('nft list table bridge hg1_guard; cat /sys/class/net/br-lan/bridge/vlan_filtering')
        for source, srcdev, dest, dstdev, label in ((ac, 'ac0', client, 'client0', 'upstream-to-Ethernet'),
                                                  (client, 'client0', ac, 'ac0', 'Ethernet-to-upstream')):
            result = output/(label+'.json')
            rx = spawn(nsargs(dest, sys.executable, SELF, '--rx', dstdev, str(result)), label+'-rx')
            wait_for(lambda: Path(str(result)+'.ready').exists())
            ns(source, sys.executable, SELF, '--tx', srcdev)
            rx.wait(timeout=25)
            counts = json.loads(result.read_text())
            check(label+': 4094 VIDs, PCP/DEI, VID0, QinQ and untagged bytes preserved',
                  rx.returncode == 0 and counts['missing'] == 0 and counts['modified'] == 0, **counts)
        # Exercise the installed target compiler and tc binary on real frames.
        # These manually configured rules do not synthesize an OLT association.
        from vlan_packet_lab import multicast_suite, stack_suite, suite
        vm.run("set -e; tc qdisc show dev gpon0 | grep -q 'qdisc clsact ' || tc qdisc add dev gpon0 clsact; "
               "tc chain add dev gpon0 ingress chain 19")
        for test_name, build_rules, description in (
            ('translation', suite, 'retag, QinQ pop/inner rewrite, push, PCP/DEI and unmatched frames'),
            ('multicast', multicast_suite, 'IPv4 and IPv6 multicast MAC, VLAN tags and unicast controls'),
            ('tag-stack', stack_suite, 'complete QinQ removal and restoration with tagged controls'),
        ):
            rules, pairs = build_rules('downstream')
            reverse, _ = build_rules('upstream')
            rules += reverse
            config = []
            for index, rule in enumerate(rules):
                section = 'hg1.lab_vlan%d' % index
                config.append('set '+section+'=vlan_rule')
                config.extend('set '+section+'.'+key+'='+value for key,value in rule.items())
            config.append('commit hg1')
            vm.run("printf '%s\\n' " + ' '.join(shlex.quote(line) for line in config) + ' | uci batch', timeout=180)
            vm.run('hg1-vlan render > /tmp/hg1-vlan-plan && hg1-vlan apply /tmp/hg1-vlan-plan; '
                   'tc -s filter show dev gpon0 ingress chain 4094; tc -s filter show dev gpon0 egress chain 4094', timeout=90)
            packet_file=output/(test_name+'-packets.json')
            packet_file.write_text(json.dumps(pairs))
            packet_program=str(Path(__file__).with_name('vlan_packet_lab.py'))
            for source,srcdev,dest,dstdev,label in ((ac,'ac0',client,'client0',test_name+'-downstream'),
                                                   (client,'client0',ac,'ac0',test_name+'-upstream')):
                result=output/(label+'.json')
                rx=spawn(nsargs(dest,sys.executable,packet_program,'rx',dstdev,str(packet_file),str(result)),label+'-rx')
                wait_for(lambda:Path(str(result)+'.ready').exists())
                ns(source,sys.executable,packet_program,'tx',srcdev,str(packet_file))
                rx.wait(timeout=40)
                counts=json.loads(result.read_text())
                check(label+': '+description,
                      rx.returncode==0 and counts['missing']==0 and counts['modified']==0,**counts)
            vm.run('tc -s filter show dev gpon0 ingress chain 4094; tc -s filter show dev gpon0 egress chain 4094')
            cleanup=['delete hg1.lab_vlan%d' % index for index in range(len(rules))]+['commit hg1']
            vm.run("printf '%s\\n' "+' '.join(shlex.quote(line) for line in cleanup)+' | uci batch; '
                   'hg1-vlan render > /tmp/hg1-vlan-empty; hg1-vlan apply /tmp/hg1-vlan-empty')
            vm.run("set -e; ingress=$(tc -j chain show dev gpon0 ingress); egress=$(tc -j chain show dev gpon0 egress); "
                   "printf '%s' \"$ingress\" | jsonfilter -e '@[*].chain' | grep -qx 19; "
                   "! printf '%s\\n%s\\n' \"$ingress\" \"$egress\" | grep -Eq '\"chain\"[[:space:]]*:[[:space:]]*4094([^0-9]|$)'")
            check(test_name+': replacing rules removes the owned chains and keeps the independent chain',True)
        vm.run('tc chain del dev gpon0 ingress chain 19')
        vm.run('uci set hg1.main.mode=router; uci commit hg1; /usr/sbin/hg1-network plan > /tmp/hg1-policy; '
               'uci batch < /tmp/hg1-policy; nft delete table bridge hg1_guard; /etc/init.d/network restart; '
               '/etc/init.d/firewall restart; /etc/init.d/dnsmasq restart', timeout=180)
        wait_wan('198.51.100.43')
        check('Saved PPPoE VLAN resumes after returning to router mode',
              ns(client, sys.executable, '-c', udp_probe).strip() == '198.51.100.43:hg1')
        vm.run('cat /proc/meminfo; logread | tail -n 70')
        # Provider still offers VLAN 20; the router terminates local VLAN 30.
        translate=['set network.wan.device=gpon0.30']
        for name,direction,source_vid,target_vid in (('down','downstream','20','30'),('up','upstream','30','20')):
            section='hg1.router_translation_'+name
            translate += ['set '+section+'=vlan_rule']
            for key,value in dict(enabled='1',direction=direction,depth='1',outer_proto='802.1Q',
                                  outer_vid=source_vid,operation='retag_outer',new_vid=target_vid).items():
                translate.append('set '+section+'.'+key+'='+value)
        translate+=['commit network','commit hg1']
        vm.run("printf '%s\\n' "+' '.join(shlex.quote(line) for line in translate)+' | uci batch')
        vm.run('/etc/init.d/network stop; hg1-network plan > /tmp/hg1-policy && uci batch < /tmp/hg1-policy && '
               'hg1-vlan render > /tmp/hg1-vlan-plan && hg1-vlan apply /tmp/hg1-vlan-plan && '
               '/etc/init.d/network start; /etc/init.d/firewall restart; /etc/init.d/dnsmasq restart',timeout=180)
        # A retained local VLAN 20 device can hide a virtual NIC receive-filter
        # mismatch. The provider tag must be accepted only through translation.
        vm.run('if test -e /sys/class/net/gpon0.20; then ip link delete dev gpon0.20; fi; '
               'test ! -e /sys/class/net/gpon0.20 && test -e /sys/class/net/gpon0.30')
        check('Translated router uses local VLAN 30 without a retained VLAN 20 device', True)
        vm.run('ip -d link show dev gpon0; ip -d link show dev gpon0.30; '
               'tc -s filter show dev gpon0 ingress chain 4094; '
               'tc -s filter show dev gpon0 egress chain 4094')
        wait_wan('198.51.100.43')
        check('Router PPPoE works with provider VLAN 20 translated to local VLAN 30',True)
        check('Router NAT works through bidirectional VLAN translation',
              ns(client,sys.executable,'-c',udp_probe).strip()=='198.51.100.43:hg1')
        vm.reboot_to_exit()
        check('No guest kernel panic or OOM during network tests', not any(s in vm.output for s in (b'Kernel panic', b'Out of memory:', b'oom-kill:')))
        report['status'] = 'PASS'
    except BaseException as error:
        report['status'] = 'FAIL'
        report['error'] = str(error)
        report['lab_processes'] = [dict(command=proc.args, returncode=proc.poll())
                                   for proc in children]
        if vm and vm.proc.poll() is None:
            try:
                vm.run('ip addr; ip route; tc qdisc show dev gpon0; '
                       'tc -s filter show dev gpon0 ingress; '
                       'tc -s filter show dev gpon0 egress; '
                       'tc -s filter show dev gpon0 ingress chain 4094; '
                       'tc -s filter show dev gpon0 egress chain 4094; '
                       'cat /var/run/hg1-vlan.batch; '
                       'logread | tail -n 100', timeout=15, check=False)
            except Exception:
                pass
        raise
    finally:
        if vm:
            vm.close()
        for proc in reversed(children):
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except sp.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=3)
        for handle in handles:
            handle.close()
        save(output/'qemu-network.json', report)


def main():
    if len(sys.argv) > 1 and sys.argv[1] == '--rx':
        packet_receiver(sys.argv[2], sys.argv[3])
        return
    if len(sys.argv) > 1 and sys.argv[1] == '--tx':
        s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW)
        s.bind((sys.argv[2], 0))
        for frame in frames():
            s.send(frame)
            time.sleep(.001)
        return
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--rootfs', type=Path, help='Use an archived HG1 SquashFS binary')
    parser.add_argument('--isolated', nargs=2)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--half-bridge', action='store_true')
    mode.add_argument('--named-qinq', action='store_true', help='Test a named stacked PPPoE WAN with direct VLAN bridging')
    mode.add_argument('--gateway-services', action='store_true')
    mode.add_argument('--gateway-dhcp', action='store_true')
    mode.add_argument('--pppoe-ipv6-bridge', action='store_true',
                      help='Test delegated IPv6, WAN firewall policy and direct VLAN forwarding through a PPPoE outage')
    mode.add_argument('--pppoe-ipv6', action='store_true', help='Test dual-stack PPPoE with DHCPv6 PD and SLAAC')
    mode.add_argument('--ipoe-ipv6', action='store_true', help='Test dual-stack IPoE with selective VLAN bridging')
    args = parser.parse_args()
    if os.geteuid() != 0:
        raise SystemExit('Run as root: the runner creates isolated namespaces before touching networking.')
    if (args.pppoe_ipv6 or args.ipoe_ipv6 or args.pppoe_ipv6_bridge) and not all(shutil.which(name) for name in ('kea-dhcp6', 'radvd')):
        parser.error('The IPv6 tests require kea-dhcp6 and radvd in PATH')
    if args.isolated is None:
        os.execvp('unshare', ['unshare', '--mount', '--net', '--pid', '--fork', '--kill-child=TERM',
                             '--mount-proc', '--propagation', 'private', sys.executable, '-B', SELF,
                             '--kernel', str(args.kernel.resolve()), '--output', str(args.output.resolve()),
                             '--isolated', os.readlink('/proc/self/ns/net'), os.readlink('/proc/self/ns/mnt')] +
                             (['--half-bridge'] if args.half_bridge else []) +
                             (['--named-qinq'] if args.named_qinq else []) +
                             (['--gateway-services'] if args.gateway_services else []) +
                             (['--gateway-dhcp'] if args.gateway_dhcp else []) +
                             (['--pppoe-ipv6'] if args.pppoe_ipv6 else []) +
                             (['--pppoe-ipv6-bridge'] if args.pppoe_ipv6_bridge else []) +
                             (['--ipoe-ipv6'] if args.ipoe_ipv6 else []) +
                             (['--rootfs', str(args.rootfs.resolve())] if args.rootfs else []))
    lab(args.kernel.resolve(), args.output.resolve(), *args.isolated, half_bridge=args.half_bridge,
        gateway_services=args.gateway_services, gateway_dhcp=args.gateway_dhcp,
        pppoe_ipv6=args.pppoe_ipv6, ipoe_ipv6=args.ipoe_ipv6, named_qinq=args.named_qinq,
        rootfs_source=args.rootfs.resolve() if args.rootfs else None, pppoe_ipv6_bridge=args.pppoe_ipv6_bridge)


if __name__ == '__main__':
    main()
