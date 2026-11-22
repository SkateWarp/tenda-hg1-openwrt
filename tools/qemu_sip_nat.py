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
from qemu_sip_proxy import ip, voice_network, management_https, answer, offer, request
from qemu_sip_proxy import LAN_DEVICE, LAN_PEER, REGISTRAR, VOICE_DEVICE


PACKAGE = 'kmod-hg1-sip-nat'
MODULES = ('nf_conntrack_sip', 'nf_nat_sip')


def invite(call, address, rtp):
    wire = request('INVITE', call, offer(address, rtp)).replace(b':15060 SIP/', b':5060 SIP/')
    return wire.replace(LAN_PEER.encode(), address.encode())


def media_target(packet, address):
    headers, body = packet.decode('ascii').split('\r\n\r\n', 1)
    length, = [int(line.split(':', 1)[1]) for line in headers.split('\r\n')
               if line.lower().startswith('content-length:')]
    assert length == len(body), (length, len(body))
    rows = body.split('\r\n')
    assert f'c=IN IP4 {address}' in rows, rows
    port, = [int(row.split()[1]) for row in rows if row.startswith('m=audio ')]
    assert 0 < port < 65536, port
    return address, port


def rtp(ssrc, fill):
    return struct.pack('!BBHII', 0x80, 0, 1, 160, ssrc) + bytes([fill]) * 160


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
        assert peer[0] == VOICE_DEVICE and packet.startswith(b'INVITE ')
        voice_target = media_target(packet, VOICE_DEVICE)
        expectations = vm.run('cat /proc/net/nf_conntrack_expect')
        assert any(f'dst={VOICE_DEVICE} ' in row and f'dport={voice_target[1]} ' in row + ' '
                   for row in expectations.splitlines()), expectations
        checks.append('The first authorized INVITE creates a SIP media expectation and rewrites SDP')

        reply = answer(packet, offer(REGISTRAR, 20020)).replace(b':15060>', b':5060>')
        server.sendto(reply, peer)
        response, source = client.recvfrom(8192)
        assert source == (LAN_DEVICE, 15050) and response.startswith(b'SIP/2.0 200 OK')
        assert b'Call-ID: nat-allowed-first\r\n' in response
        lan_target = media_target(response, LAN_DEVICE)
        checks.append('The corresponding 200 OK advertises a translated media endpoint on the LAN')

        # Both addresses in SDP belong to the guest. A packet cannot reach
        # either application directly through the shared host network namespace.
        downstream = rtp(12, 0x55)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as unrelated:
            unrelated.bind(('198.18.40.3', 20020))
            unrelated.sendto(rtp(14, 0xEE), voice_target)
            lan_rtp.settimeout(2)
            try:
                lan_rtp.recvfrom(8192)
            except socket.timeout:
                pass
            else:
                raise AssertionError('Unrelated provider-side RTP reached the LAN')
            lan_rtp.settimeout(20)
        voice_rtp.sendto(downstream, voice_target)
        received, source = lan_rtp.recvfrom(8192)
        assert (received, source) == (downstream, lan_target), source
        checks.append('The media expectation accepts RTP from the SIP provider on the voice VLAN')
        checks.append('An unrelated address on the voice VLAN cannot deliver RTP to this call')

        upstream = rtp(13, 0xAA)
        lan_rtp.sendto(upstream, lan_target)
        received, source = voice_rtp.recvfrom(8192)
        assert (received, source) == (upstream, voice_target), source
        checks.append('Return RTP from the LAN reaches the provider from the endpoint in the offer')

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
        return {
            'provider_received_offer': {'address': voice_target[0], 'rtp_port': voice_target[1]},
            'client_received_answer': {'address': lan_target[0], 'rtp_port': lan_target[1]},
            'rtp_bytes_received_from_provider': len(downstream),
            'rtp_bytes_received_from_client': len(upstream),
        }


def lab(args):
    if os.readlink('/proc/self/ns/net') == args.isolated:
        raise RuntimeError('The SIP NAT test requires an isolated network')
    kernel_config = (args.kernel.parent/'.config').read_text().splitlines()
    assert 'CONFIG_NF_CONNTRACK_SIP=y' in kernel_config and 'CONFIG_NF_NAT_SIP=y' in kernel_config
    image, overlay, report = inputs(args.kernel, args.output, args.rootfs, overlay_bytes=0x1a0000)
    feed = json.loads((args.feed/'package-feed.json').read_text())
    assert feed['rootfs']['sha256'] == report['rootfs']['sha256']
    report['scope'] += (' Kernel SIP helpers are built into this Malta control kernel. '
                        'The fixture supplies their sysfs directories if built-ins omit them. '
                        'APK install scripts are skipped to avoid loading the board modules; '
                        'the actual firewall planner and removal scripts are exercised.')
    report['network_isolated'] = True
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
        report['call'] = check_packets(vm, report['checks'])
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
