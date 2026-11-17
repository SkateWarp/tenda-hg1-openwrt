"""Install the signed SIP proxy and exercise voice signaling and RTP in MIPS QEMU."""

import argparse
import functools
import http.server
import json
import os
from pathlib import Path
import shlex
import socket
import ssl
import struct
import subprocess
import sys
import tarfile
import threading
import time
import urllib.error
import urllib.request

from qemu_iptv_package import attach_optical_fixture, settled
from qemu_ethernet_base import VM, inputs, record, save


LAN_PEER, LAN_DEVICE = '192.168.1.10', '192.168.1.12'
REGISTRAR, VOICE_DEVICE = '198.18.40.1', '198.18.40.2'
PACKAGES = ('tenda-hg1-gateway-services', 'tenda-hg1-sip-proxy', 'libpthread')


def ip(*args):
    subprocess.run(['ip', *args], check=True)


def voice_network():
    ip('link', 'set', 'lo', 'up')
    network = []
    for i, label in enumerate(('lan', 'voice')):
        dev = 'test-' + label
        ip('tuntap', 'add', 'name', dev, 'mode', 'tap')
        ip('link', 'set', dev, 'up')
        network.extend(['-netdev', f'tap,id={label},ifname={dev},script=no,downscript=no',
                        '-device', f'virtio-net-pci,netdev={label},mac=52:54:00:12:34:0{i+1},romfile=,ctrl_vlan=off'])
    ip('addr', 'add', LAN_PEER+'/24', 'dev', 'test-lan')
    ip('link', 'add', 'link', 'test-voice', 'name', 'test-voice.40', 'type', 'vlan', 'id', '40')
    ip('addr', 'add', REGISTRAR+'/24', 'dev', 'test-voice.40')
    ip('addr', 'add', '198.18.40.3/24', 'dev', 'test-voice.40')
    ip('link', 'set', 'test-voice.40', 'up')
    return network


def management_https():
    url = f'https://{LAN_DEVICE}/cgi-bin/luci/'
    context = ssl._create_unverified_context()
    deadline = time.monotonic() + 40
    while time.monotonic() < deadline:
        try:
            with urllib.request.urlopen(url, context=context, timeout=4) as response:
                if response.status == 200 and b'luci-static' in response.read(262144):
                    return
        except urllib.error.HTTPError as error:
            if error.code == 403 and b'luci-static' in error.read(262144):
                return
        except OSError:
            pass
        time.sleep(0.5)
    raise RuntimeError('LuCI did not respond over the isolated LAN')


def message(rows, sdp=''):
    if sdp:
        rows = [*rows, 'Content-Type: application/sdp']
    text = '\r\n'.join([*rows, f'Content-Length: {len(sdp)}', '', sdp])
    return text.encode('ascii')


def request(method, call_id, sdp=''):
    registering = method == 'REGISTER'
    uri = f'sip:{REGISTRAR}:15060' if registering else f'sip:3002@{REGISTRAR}:15060'
    called = '3001' if registering else '3002'
    return message([f'{method} {uri} SIP/2.0',
                    f'Via: SIP/2.0/UDP {LAN_PEER}:17000;branch=z9hG4bK-{call_id};rport',
                    'Max-Forwards: 70', f'From: <sip:3001@{REGISTRAR}>;tag=lan',
                    f'To: <sip:{called}@{REGISTRAR}>', f'Call-ID: {call_id}',
                    f'CSeq: 1 {method}', f'Contact: <sip:3001@{LAN_PEER}:17000>', 'Expires: 120'], sdp)


def answer(packet, sdp=''):
    rows = ['SIP/2.0 200 OK']
    registering = packet.startswith(b'REGISTER ')
    for line in packet.decode('ascii').split('\r\n')[1:]:
        name = line.partition(':')[0].lower()
        if name in ('via', 'from', 'to', 'call-id', 'cseq') or (registering and name == 'contact'):
            rows.append(line + ';tag=voice' if name == 'to' and ';tag=' not in line else line)
    if not registering:
        rows.append(f'Contact: <sip:3002@{REGISTRAR}:15060>')
    return message(rows, sdp)


def offer(address, port):
    return '\r\n'.join(['v=0', f'o=- 1 1 IN IP4 {address}', 's=Local test',
                       f'c=IN IP4 {address}', 't=0 0', f'm=audio {port} RTP/AVP 0',
                       'a=rtpmap:0 PCMU/8000', 'a=sendrecv', ''])


def media_endpoint(packet, address):
    lines = packet.decode('ascii').split('\r\n')
    assert f'c=IN IP4 {address}' in lines, lines
    port, = [int(line.split()[1]) for line in lines if line.startswith('m=audio ')]
    assert 16384 <= port <= 16447
    return address, port


def packet_tests(checks):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as registrar, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as lan_rtp, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as voice_rtp:
        for sock, address in ((client, (LAN_PEER, 17000)), (registrar, (REGISTRAR, 15060)),
                              (lan_rtp, (LAN_PEER, 20000)), (voice_rtp, (REGISTRAR, 20020))):
            sock.bind(address)
            sock.settimeout(16)

        client.sendto(request('REGISTER', 'hg1-local-reg'), (LAN_DEVICE, 15050))
        packet, peer = registrar.recvfrom(8192)
        assert peer == (VOICE_DEVICE, 15050) and packet.startswith(b'REGISTER ')
        assert any(VOICE_DEVICE.encode() in line for line in packet.splitlines()
                   if line.lower().startswith(b'contact:'))
        registrar.sendto(answer(packet), peer)
        response, peer = client.recvfrom(8192)
        assert response.startswith(b'SIP/2.0 200 OK\r\n') and b'hg1-local-reg' in response
        assert peer == (LAN_DEVICE, 15050)
        checks.append('The installed proxy registers across the LAN and configured voice VLAN')

        client.sendto(request('INVITE', 'hg1-local-call', offer(LAN_PEER, 20000)), (LAN_DEVICE, 15050))
        invitation, peer = registrar.recvfrom(8192)
        assert invitation.startswith(b'INVITE ') and b'hg1-local-call' in invitation
        voice_relay = media_endpoint(invitation, VOICE_DEVICE)
        registrar.sendto(answer(invitation, offer(REGISTRAR, 20020)), peer)
        response, peer = client.recvfrom(8192)
        assert response.startswith(b'SIP/2.0 200 OK\r\n') and b'hg1-local-call' in response
        lan_relay = media_endpoint(response, LAN_DEVICE)
        checks.append('The call offer and answer advertise the correct interfaces and relay ports')

        def rtp(ssrc):
            return struct.pack('!BBHII', 0x80, 0, 1, 160, ssrc) + b'\x55' * 160

        lan_rtp.sendto(rtp(123), lan_relay)
        voice_packet, peer = voice_rtp.recvfrom(8192)
        assert voice_packet == rtp(123) and peer[0] == VOICE_DEVICE
        voice_rtp.sendto(rtp(456), voice_relay)
        lan_packet, peer = lan_rtp.recvfrom(8192)
        assert lan_packet == rtp(456) and peer[0] == LAN_DEVICE
        checks.append('RTP crosses the configured voice VLAN in both directions')

        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as unrelated:
            unrelated.bind(('198.18.40.3', 20020))
            unrelated.sendto(rtp(789), voice_relay)
            lan_rtp.settimeout(2)
            try:
                lan_rtp.recvfrom(8192)
            except socket.timeout:
                pass
            else:
                raise AssertionError('Unrelated voice-side RTP was delivered')
        checks.append('RTP from an unconfigured voice-side address is blocked')


def lab(args):
    if os.readlink('/proc/self/ns/net') == args.isolated:
        raise RuntimeError('Refusing to modify networking outside the lab namespace')
    image, overlay, report = inputs(args.kernel, args.output, args.rootfs)
    feed = json.loads((args.feed/'package-feed.json').read_text())
    assert feed['rootfs']['sha256'] == report['rootfs']['sha256']
    report['checks'] = []
    report['network_isolated'] = True
    report['scope'] += ' Optical board controls are synthetic; package scripts, SIP and RTP are exercised.'

    bundle = args.output/'sip-proxy-apks.tar'
    report['packages'] = {}
    with tarfile.open(bundle, 'w') as tar:
        for package in PACKAGES:
            name = f"{package}-{feed['optional_packages'][package]}.apk"
            path = args.feed/name
            assert record(path) == feed['files'][name]
            report['packages'][name] = feed['files'][name]
            tar.add(path, arcname=name)

    network = voice_network()
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(args.output))
    server = http.server.ThreadingHTTPServer((LAN_PEER, 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    vm = VM(args.kernel, image, args.output/'boot', overlay, network=network)
    try:
        vm.boot()
        ready = "grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof netifd && pidof uhttpd"
        vm.run(settled(ready, 105), timeout=150)
        management_https()
        vm.run(f'wget -T 20 http://{LAN_PEER}:{server.server_port}/{bundle.name} -O /tmp/sip-apks.tar && '
               'mkdir /tmp/sip-apks && tar -xf /tmp/sip-apks.tar -C /tmp/sip-apks && '
               'test -x /usr/bin/unxz && apk --network=no add /tmp/sip-apks/*.apk')
        attach_optical_fixture(vm)
        rows = ['set hg1.main.mode=router', 'set hg1.main.ipv6=0',
                'set network.wan.proto=none', 'set hg1_services.voice.enabled=1',
                'set hg1_services.voice.vid=40', 'set hg1_services.voice.proto=static',
                f'set hg1_services.voice.address={VOICE_DEVICE}/24',
                'set hg1_services.voice.sip_mode=proxy', f'set hg1_services.voice.sip_client={LAN_PEER}',
                f'set hg1_services.voice.sip_server={REGISTRAR}', 'set hg1_services.voice.sip_server_port=15060',
                'set hg1_services.voice.sip_listen_port=15050', 'commit hg1', 'commit network', 'commit hg1_services']
        vm.run("printf '%s\\n' " + ' '.join(map(shlex.quote, rows)) + ' | uci batch && '
               'cp /etc/config/hg1_services /tmp/saved-sip-profile && /etc/init.d/hg1-network reload', timeout=165)
        vm.run(settled("pidof siproxd >/dev/null && "
                       "awk '/^Uid:/ {ok = ($2 == 65534)} END {exit !ok}' /proc/$(pidof siproxd)/status"),
               timeout=125)
        vm.run("nft list chain inet fw4 input_hg1voice | grep -F 'ip saddr 198.18.40.1 udp dport 15050' && "
               "ip -4 route get 198.18.40.1 | grep -q 'dev gpon0.40'")
        report['checks'].append('The signed APK starts the managed proxy as nobody with a scoped voice rule')
        management_https()
        packet_tests(report['checks'])
        vm.run('uci set hg1_services.voice.sip_mode=route && /etc/init.d/hg1-sip-proxy reload')
        vm.run(settled('! pidof siproxd', attempts=20), timeout=100)
        vm.run('uci revert hg1_services && /etc/init.d/hg1-sip-proxy reload')
        vm.run(settled('pidof siproxd >/dev/null'), timeout=125)
        report['checks'].append('Reloading the service withdraws and restores the proxy with the selected mode')
        vm.run('apk --network=no del tenda-hg1-sip-proxy && '
               'cmp /tmp/saved-sip-profile /etc/config/hg1_services', timeout=165)
        vm.run(settled('! pidof siproxd && ! uci -q get firewall.hg1_sip_signal && '
                       '! uci -q get firewall.hg1_sip_media && ! uci -q get network.hg1_voice',
                       attempts=25), timeout=105)
        management_https()
        report['checks'].append('Removing the SIP APK withdraws the proxy and keeps its profile and LuCI')
        report['status'] = 'PASS'
    except BaseException as error:
        report.update(status='FAIL', error=str(error))
        if vm.proc.poll() is None:
            report['guest_state'] = vm.run('ip -4 route show table 10400; '
                'ubus call service list \'{"name":"hg1-sip-proxy"}\'; '
                'logread | grep -E "siproxd|hg1-sip-proxy|hg1-network" | tail -40', check=False)
        raise
    finally:
        vm.close()
        server.shutdown()
        server.server_close()
        save(args.output/'sip-proxy.json', report)
        print(json.dumps({k: report[k] for k in ('status', 'checks')}, indent=2), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('kernel', 'rootfs', 'feed', 'output'):
        parser.add_argument('--' + key, required=True, type=Path)
    parser.add_argument('--isolated', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.isolated is None:
        os.execvp('unshare', ['unshare', '--user', '--map-root-user', '--net', sys.executable,
                             str(Path(__file__).resolve()), *sys.argv[1:],
                             '--isolated', os.readlink('/proc/self/ns/net')])
    lab(args)


if __name__ == '__main__':
    main()
