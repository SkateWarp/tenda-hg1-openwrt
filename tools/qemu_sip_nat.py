"""Exercise the installed SIP NAT settings and native helper in a private MIPS guest."""

import argparse
import functools
import http.server
import json
import os
from pathlib import Path
import shlex
import socket
import struct
import sys
import tarfile
import threading

from qemu_ethernet_base import VM, inputs, record, save
from qemu_iptv_package import attach_optical_fixture, settled
from qemu_sip_proxy import ip, voice_network, management_https, offer, request
from qemu_sip_proxy import LAN_DEVICE, LAN_PEER, REGISTRAR, VOICE_DEVICE


PACKAGE = 'kmod-hg1-sip-nat'
MODULES = ('nf_conntrack_sip', 'nf_nat_sip')


def invite(call, address, rtp):
    wire = request('INVITE', call, offer(address, rtp)).replace(b':15060 SIP/', b':5060 SIP/')
    return wire.replace(LAN_PEER.encode(), address.encode())


def check_packets(vm, checks):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as lan_rtp, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as voice_rtp, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as other:
        for sock, addr in ((client, (LAN_PEER, 17000)), (server, (REGISTRAR, 5060)),
                           (lan_rtp, (LAN_PEER, 20000)), (voice_rtp, (REGISTRAR, 20020)),
                           (other, ('192.168.1.11', 17000))):
            sock.bind(addr)
            sock.settimeout(20)
        client.sendto(invite('nat-allowed-first', LAN_PEER, 20000), (LAN_DEVICE, 15050))
        packet, peer = server.recvfrom(8192)
        assert peer[0] == VOICE_DEVICE
        rows = packet.decode('ascii').split('\r\n')
        assert f'c=IN IP4 {VOICE_DEVICE}' in rows, rows
        port, = [int(row.split()[1]) for row in rows if row.startswith('m=audio ')]
        expectations = vm.run('cat /proc/net/nf_conntrack_expect')
        assert f'dst={VOICE_DEVICE}' in expectations and f'dport={port}' in expectations, expectations
        checks.append('The first authorized INVITE creates a SIP media expectation and rewrites SDP')
        payload = struct.pack('!BBHII', 0x80, 0, 1, 160, 12) + b'\x55' * 160
        voice_rtp.sendto(payload, (VOICE_DEVICE, port))
        received, _ = lan_rtp.recvfrom(8192)
        assert received == payload
        checks.append('Related RTP arrives at the LAN client through the voice VLAN')

        other.sendto(invite('nat-unrelated', '192.168.1.11', 20002), (LAN_DEVICE, 15050))
        server.settimeout(2)
        try:
            server.recvfrom(8192)
        except socket.timeout:
            pass
        else:
            raise AssertionError('The listener forwarded a request from an unconfigured LAN client')
        assert 'dport=20002' not in vm.run('cat /proc/net/nf_conntrack_expect')
        checks.append('An unconfigured LAN client cannot use the SIP NAT listener')


def lab(args):
    if os.readlink('/proc/self/ns/net') == args.isolated:
        raise RuntimeError('The SIP NAT test requires an isolated network')
    kernel_config = (args.kernel.parent/'.config').read_text().splitlines()
    assert 'CONFIG_NF_CONNTRACK_SIP=y' in kernel_config and 'CONFIG_NF_NAT_SIP=y' in kernel_config
    image, overlay, report = inputs(args.kernel, args.output, args.rootfs)
    feed = json.loads((args.feed/'package-feed.json').read_text())
    assert feed['rootfs']['sha256'] == report['rootfs']['sha256']
    report['scope'] += (' Kernel SIP helpers are built into this Malta control kernel. '
                        'The fixture supplies their sysfs directories if built-ins omit them. '
                        'APK install scripts are skipped to avoid loading the board modules; '
                        'the actual firewall planner and removal scripts are exercised.')
    report['checks'], report['packages'] = [], {}
    bundle = args.output/'sip-nat-apks.tar'
    with tarfile.open(bundle, 'w') as tar:
        for name in ('tenda-hg1-gateway-services', PACKAGE):
            apk = f"{name}-{feed['optional_packages'][name]}.apk"
            identity = record(args.feed/apk)
            assert identity == feed['files'][apk]
            report['packages'][apk] = identity
            tar.add(args.feed/apk, arcname=apk)

    network = voice_network()
    ip('addr', 'add', '192.168.1.11/24', 'dev', 'test-lan')
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(args.output))
    server = http.server.ThreadingHTTPServer((LAN_PEER, 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    vm = VM(args.kernel, image, args.output/'boot', overlay, network=network)
    try:
        vm.boot()
        ready = "grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof netifd >/dev/null"
        vm.run(settled(ready, 105), timeout=150)
        management_https()
        vm.run(f'wget -T 20 http://{LAN_PEER}:{server.server_port}/{bundle.name} -O /tmp/nat-apks.tar && '
               'mkdir /tmp/nat-apks && tar -xf /tmp/nat-apks.tar -C /tmp/nat-apks && '
               'apk --no-scripts --network=no add /tmp/nat-apks/*.apk')
        attach_optical_fixture(vm, MODULES)
        rows = ['set hg1.main.mode=router', 'set hg1.main.ipv6=0', 'set network.wan.proto=none',
                'set firewall.@defaults[0].auto_helper=1', 'set hg1_services.voice.enabled=1',
                'set hg1_services.voice.vid=40', 'set hg1_services.voice.proto=static',
                f'set hg1_services.voice.address={VOICE_DEVICE}/24',
                'set hg1_services.voice.sip_mode=nat', f'set hg1_services.voice.sip_client={LAN_PEER}',
                f'set hg1_services.voice.sip_server={REGISTRAR}', 'set hg1_services.voice.sip_listen_port=15050',
                'commit hg1', 'commit network', 'commit firewall', 'commit hg1_services']
        vm.run("printf '%s\\n' " + ' '.join(map(shlex.quote, rows)) + ' | uci batch && '
               'cp /etc/config/hg1_services /tmp/saved-sip-profile && /etc/init.d/hg1-network reload',
               timeout=170)
        vm.run(settled("ip -4 route get 198.18.40.1 | grep -q 'dev gpon0.40'"), timeout=125)
        raw = vm.run('nft list chain inet fw4 helper_lan')
        matched = [line for line in raw.splitlines()
                   if '\t' in line and 'ct helper set "sip"' in line]
        assert len(matched) == 1 and LAN_PEER in matched[0] and REGISTRAR in matched[0], raw
        report['checks'].append('The installed policy compiles only an explicit SIP helper rule')
        management_https()
        check_packets(vm, report['checks'])
        vm.run(f'apk --network=no del {PACKAGE} && '
               'cmp /tmp/saved-sip-profile /etc/config/hg1_services', timeout=170)
        vm.run('! uci -q get firewall.hg1_sip_helper && ! uci -q get firewall.hg1_sip_dnat && '
               '! nft list table inet fw4 | grep -q \'ct helper set "sip"\'')
        management_https()
        report['checks'].append('Removing SIP NAT withdraws the configured listener and preserves the profile')
        report['status'] = 'PASS'
    except BaseException as error:
        report.update(status='FAIL', error=str(error))
        if vm.proc.poll() is None:
            report['guest_state'] = vm.run('cat /proc/net/nf_conntrack_expect; '
                                           'nft list chain inet fw4 helper_lan; '
                                           'logread | grep -E "hg1-network|SIP" | tail -30', check=False)
        raise
    finally:
        vm.close()
        server.shutdown()
        server.server_close()
        save(args.output/'sip-nat.json', report)
        print(json.dumps({key: report[key] for key in ('status', 'checks')}, indent=2), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('kernel', 'rootfs', 'feed', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--isolated', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.isolated is None:
        os.execvp('unshare', ['unshare', '--user', '--map-root-user', '--net', sys.executable,
                             str(Path(__file__).resolve()), *sys.argv[1:],
                             '--isolated', os.readlink('/proc/self/ns/net')])
    lab(args)


if __name__ == '__main__':
    main()
