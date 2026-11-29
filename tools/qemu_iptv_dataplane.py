"""Qualify split IPTV membership and routed UDP with two private Malta virtio links."""
import argparse
import functools
import hashlib
import http.server
import json
import os
from pathlib import Path
import re
import secrets
import shlex
import socket
import struct
import subprocess
import sys
import threading
import time

from qemu_ethernet_base import VM, inputs, record, save
from qemu_iptv_package import ACTIVE, GATEWAY, IPTV, attach_optical_fixture, ethernet_digest, package_version, settled

LAN = '192.168.1.4'
SOURCE = '198.18.60.10'
MEMBER = '198.18.60.2'
GROUP = '239.76.54.31'
PORT = 19987
COUNT = 24
WAN_MAC = bytes.fromhex('525400123402')
PROVIDER = bytes.fromhex('020000605070')
GROUP_MAC = bytes.fromhex('01005e4c361f')


def checksum(data):
    if len(data) % 2:
        data += b'\0'
    total = sum(n[0] for n in struct.iter_unpack('!H', data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return ~total & 0xffff


def ipframe(vid, dest_mac, source, dest, protocol, body):
    options = b'\x94\x04\x00\x00' if protocol == 2 else b''
    header = bytearray(struct.pack('!BBHHHBBH4s4s', 0x45 + len(options)//4, 0,
                       20 + len(options) + len(body), 1, 0, 1 if protocol == 2 else 8,
                       protocol, 0, socket.inet_aton(source), socket.inet_aton(dest)) + options)
    struct.pack_into('!H', header, 10, checksum(bytes(header)))
    return dest_mac + PROVIDER + struct.pack('!HHH', 0x8100, vid, 0x0800) + header + body


def udp_frame(dest, payload):
    length = len(payload) + 8
    udp = bytearray(struct.pack('!HHHH', PORT+1, PORT, length, 0) + payload)
    pseudo = socket.inet_aton(SOURCE) + socket.inet_aton(dest) + struct.pack('!BBH', 0, 17, length)
    struct.pack_into('!H', udp, 6, checksum(pseudo + udp) or 0xffff)
    return ipframe(70, GROUP_MAC if dest == GROUP else WAN_MAC, SOURCE, dest, 17, udp)


def query():
    msg = bytearray(b'\x11\x0a\0\0\0\0\0\0')
    struct.pack_into('!H', msg, 2, checksum(bytes(msg)))
    return ipframe(60, bytes.fromhex('01005e000001'), '198.18.60.1', '224.0.0.1', 2, msg)


def group_report(frame):
    """Decode subscriptions to the test group; Router Alert extends the IPv4 header."""
    if len(frame) < 34:
        return None
    ethertype = int.from_bytes(frame[12:14], 'big')
    offset, vid = 14, 0
    if ethertype == 0x8100 and len(frame) >= 38:
        tag, ethertype = struct.unpack_from('!HH', frame, 14)
        vid, offset = tag & 4095, 18
    if ethertype != 0x0800 or frame[offset+9] != 2:
        return None
    source = socket.inet_ntoa(frame[offset+12:offset+16])
    size = int.from_bytes(frame[offset+2:offset+4], 'big')
    packet = frame[offset + 4*(frame[offset] & 15):offset+size]
    if len(packet) < 8 or checksum(packet):
        return None
    group = socket.inet_aton(GROUP)
    if packet[0] in (0x12, 0x16) and packet[4:8] == group:
        return vid, source, 'IGMPv1' if packet[0] == 0x12 else 'IGMPv2'
    if packet[0] == 0x22:
        index = 8
        for _ in range(int.from_bytes(packet[6:8], 'big')):
            if len(packet) < index+8:
                return None
            kind, aux, nsrc, address = struct.unpack_from('!BBH4s', packet, index)
            index += 8 + nsrc*4 + aux*4
            if index > len(packet):
                return None
            if address == group and (kind in (2,4) or (kind in (1,3,5) and nsrc)):
                return vid, source, 'IGMPv3'
    return None


def action_packets(vm, pref=26101):
    result = vm.run(f"tc -s filter show dev gpon0.70 ingress pref {pref} | "
                    r"sed -n 's/.*Sent [0-9]* bytes \([0-9]*\) pkt.*/TCCOUNT \1/p'")
    matches = re.findall(r'^TCCOUNT (\d+)\s*$', result, flags=re.M)
    if len(matches) != 1:
        raise RuntimeError(f'missing single ingress counter at preference {pref}')
    return int(matches[0])


def traffic(vm, result):
    nonce = secrets.token_bytes(12)
    def message(kind, seq):
        return b'IPTV-QEMU-' + nonce + kind + struct.pack('!H', seq) + bytes(range(128))
    positives = [message(b'M', i) for i in range(COUNT)]
    negatives = [message(b'U', i) for i in range(COUNT)]
    warm = message(b'W', 0)
    reports, received = [], []
    wrong = 0
    ran = result['traffic'] = {}
    lan_index = socket.if_nametoindex('tvlan')
    with socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(3)) as wire, \
         socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP) as lan:
        wire.bind(('tvwan', 0))
        wire.setsockopt(263, 8, 1)  # SOL_PACKET, PACKET_AUXDATA
        wire.setblocking(False)
        lan.setsockopt(socket.IPPROTO_IP, 8, 1)  # IP_PKTINFO
        lan.bind(('', PORT))
        lan.setblocking(False)
        lan.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(GROUP)+socket.inet_aton(LAN))

        def poll():
            nonlocal wrong
            while True:
                try:
                    frame, info, flags, addr = wire.recvmsg(65535, 128)
                except BlockingIOError:
                    break
                if addr[2] == socket.PACKET_OUTGOING:
                    continue
                for level, typ, data in info:
                    if level == 263 and typ == 8 and len(data) >= 20:
                        status, _, _, _, _, tci, tpid = struct.unpack('IIIHHHH',data[:20])
                        if status & 16:
                            frame = frame[:12]+struct.pack('!HH',tpid if status & 64 else 0x8100,tci)+frame[12:]
                found = group_report(frame)
                if found:
                    reports.append(found)
            while True:
                try:
                    data, info, flags, addr = lan.recvmsg(65535, 128)
                except BlockingIOError:
                    break
                if not data.startswith(b'IPTV-QEMU-'+nonce):
                    continue
                context = [(i, socket.inet_ntoa(dst)) for level, typ, raw in info
                           if level == socket.IPPROTO_IP and typ == 8
                           for i, _, dst in [struct.unpack('=I4s4s', raw[:12])]]
                if addr != (SOURCE, PORT+1) or context != [(lan_index, LAN if data in negatives else GROUP)]:
                    wrong += 1
                received.append(data)
        def wait_for(predicate, seconds, on_tick=None):
            end = time.monotonic()+seconds
            next_tick = 0
            while time.monotonic()<end:
                if on_tick and time.monotonic()>=next_tick:
                    on_tick()
                    next_tick=time.monotonic()+1
                poll()
                if predicate():
                    return True
                time.sleep(.03)
            return False

        has_membership = wait_for(lambda: any(x[:2] == (60, MEMBER) for x in reports), 28,
                                  lambda: wire.send(query()))
        ran['upstream_membership_observed'] = has_membership
        if not has_membership:
            raise RuntimeError('upstream group membership not seen on VLAN 60')
        print('PASS IGMP subscription on membership VLAN', flush=True)
        if not wait_for(lambda: warm in received, 22, lambda: wire.send(udp_frame(GROUP, warm))):
            raise RuntimeError('first multicast UDP datagram did not reach the LAN')
        received.clear()
        for payload in positives:
            wire.send(udp_frame(GROUP, payload))
            time.sleep(.03)
        wait_for(lambda: all(data in received for data in positives), 7)
        # The membership netdev is the proxy's routed upstream. A stream on
        # that same link must be rejected when a separate data VID was chosen.
        wrong_vlans = {vid: [message(bytes([vid]), i) for i in range(COUNT)] for vid in (60, 71)}
        for vid, payloads in wrong_vlans.items():
            for payload in payloads:
                frame = bytearray(udp_frame(GROUP, payload))
                struct.pack_into('!H', frame, 14, vid)
                wire.send(frame)
                time.sleep(.03)
        query_drops = action_packets(vm, 26099)
        redirect_count = action_packets(vm, 26100)
        for _ in range(COUNT):
            frame = bytearray(query())
            struct.pack_into('!H', frame, 14, 70)
            wire.send(frame)
            time.sleep(.03)
        wait_for(lambda: False, 2)
        ran['multicast_received_on_wrong_ingress'] = {
            str(vid): sum(pkt in received for pkt in packets) for vid, packets in wrong_vlans.items()}
        ran['wrong_vlan_igmp_sent'] = COUNT
        ran['wrong_vlan_igmp_dropped'] = action_packets(vm, 26099) - query_drops
        ran['wrong_vlan_igmp_redirected'] = action_packets(vm, 26100) - redirect_count
        if (any(ran['multicast_received_on_wrong_ingress'].values()) or
            ran['wrong_vlan_igmp_dropped'] != COUNT or ran['wrong_vlan_igmp_redirected']):
            raise RuntimeError('split IPTV membership and data arrived on the wrong VLAN')
        before = action_packets(vm)
        for payload in negatives:
            wire.send(udp_frame(LAN, payload))
            time.sleep(.03)
        wait_for(lambda: False, 3)
        after = action_packets(vm)
        actual = [data for data in received if data != warm]
        pos = [data for data in actual if data in positives]
        neg = sum(data in negatives for data in actual)
        digest = lambda packets: hashlib.sha256(b''.join(sorted(packets))).hexdigest()
        ran.update(igmp_reports=[{'vid': v, 'source': s, 'version': p} for v,s,p in sorted(set(reports))],
                   igmp_reports_on_membership_vlan=sum(v == 60 for v,_,_ in reports),
                   igmp_reports_on_data_vlan=sum(v == 70 for v,_,_ in reports),
                   multicast_sent=COUNT, multicast_received=len(pos), multicast_distinct=len(set(pos)),
                   udp_payload_bytes_sent=sum(map(len, positives)), udp_payload_bytes_received=sum(map(len, pos)),
                   sent_payload_sha256=digest(positives), received_payload_sha256=digest(pos),
                   unicast_sent=COUNT, unicast_received=neg, unrelated_or_corrupt=len(actual)-len(pos)-neg,
                   bad_source_destination_or_interface=wrong, data_vlan_unicast_drop_delta=after-before)
        if (not reports or any(x[:2] != (60, MEMBER) for x in reports) or wrong or neg
            or len(actual) != COUNT or sorted(pos) != sorted(positives) or after-before != COUNT):
            raise RuntimeError('wire delivery or isolation check failed')


def lab(args):
    if os.getpid() != 1 or os.geteuid() != 0 or os.readlink('/proc/self/ns/net') == args.isolated:
        raise RuntimeError('private network/PID namespace required')
    def host(*cmd):
        return subprocess.run(cmd, check=True, stdout=subprocess.PIPE, text=True).stdout
    if [r['ifname'] for r in json.loads(host('ip', '-j', 'link'))] != ['lo']:
        raise RuntimeError('new namespace must start with loopback only')
    for link in ('tvlan','tvwan'):
        host('ip','tuntap','add','dev',link,'mode','tap')
        host('ip','link','set',link,'up')
    host('ip','link','set','lo','up')
    host('ip','addr','add',LAN+'/24','dev','tvlan')
    host('sysctl','-qw','net.ipv4.conf.all.rp_filter=0','net.ipv4.conf.tvlan.rp_filter=0')
    image, overlay, report = inputs(args.kernel, args.output, args.rootfs, args.overlay_kib * 1024)
    feed = json.loads((args.feed/'package-feed.json').read_text())
    if ethernet_digest(feed) != report['rootfs']['sha256']:
        raise RuntimeError('rootfs differs from signed package feed')
    apks = {}
    for name in (GATEWAY, IPTV):
        fname = name+'-'+package_version(feed, name)+'.apk'
        if record(args.feed/fname) != feed['files'][fname]:
            raise RuntimeError('signed package digest mismatch')
        apks[fname] = feed['files'][fname]
    report.update(packages=apks, link_model='two isolated virtio-net links, shared Linux multicast and tc paths',
                  membership_vid=60, data_vid=70, group=GROUP, source=SOURCE, status='FAIL')
    server = http.server.ThreadingHTTPServer((LAN, 0), functools.partial(http.server.SimpleHTTPRequestHandler,
                                                                         directory=str(args.feed)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    network = []
    for i, link in enumerate(('tvlan','tvwan'), start=1):
        network += ['-netdev', f'tap,id={link},ifname={link},script=no,downscript=no',
                    '-device', f'virtio-net-pci,netdev={link},ctrl_vlan=off,mac=52:54:00:12:34:0{i},romfile=']
    vm = VM(args.kernel, image, args.output/'vm', overlay, network=network)
    try:
        vm.boot()
        ready = ("grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && "
                 "pidof netifd && ip -4 addr show dev br-lan | grep -q 'inet 192\.168\.1\.'")
        vm.run(settled(ready, attempts=90), timeout=175)
        for fname, meta in apks.items():
            path = shlex.quote('/tmp/'+fname)
            vm.run('wget -T 15 http://'+LAN+':'+str(server.server_port)+'/'+shlex.quote(fname)+' -O '+path+
                   ' && echo '+shlex.quote(meta['sha256']+'  /tmp/'+fname)+' | sha256sum -c -')
        files=' '.join(shlex.quote('/tmp/'+s) for s in apks)
        vm.run('apk --network=no verify '+files+' && apk --network=no add '+files, timeout=200)
        attach_optical_fixture(vm)
        rows = ['set hg1.main.mode=router','set hg1.main.acceleration=off','set hg1.main.ipv6=0',
                'set network.wan.proto=none','set hg1_services.iptv.enabled=1',
                'set hg1_services.iptv.membership_vid=60','set hg1_services.iptv.data_vid=70',
                'set hg1_services.iptv.proto=static','set hg1_services.iptv.address='+MEMBER+'/24',
                'commit hg1','commit network','commit hg1_services']
        vm.run("printf '%s\\n' "+' '.join(map(shlex.quote,rows))+
               ' | uci batch && /etc/init.d/hg1-network reload', timeout=180)
        vm.run(settled(ACTIVE+" && grep -qw br-lan /proc/net/ip_mr_vif"), timeout=150)
        traffic(vm,report)
        report['status']='PASS'
        print('PASS split VLAN multicast delivery and unicast exclusion', flush=True)
    except BaseException as exc:
        report['error']=str(exc)
        report['guest_state']=vm.run('cat /proc/net/ip_mr_vif /proc/net/ip_mr_cache; '
            'ip -4 addr; ip -4 route; tc -s filter show dev gpon0.70 ingress; '
            'logread | grep -Ei "omcp|hg1-iptv" | tail -25', timeout=15, check=False)
        raise
    finally:
        vm.close()
        server.shutdown()
        server.server_close()
        save(args.output/'iptv-dataplane.json', report)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for key in ('kernel','rootfs','feed','output'):
        p.add_argument('--'+key,type=Path,required=True)
    p.add_argument('--overlay-kib', type=int, choices=(1024, 1664), default=1024)
    p.add_argument('--isolated',help=argparse.SUPPRESS)
    a=p.parse_args()
    if os.geteuid()!=0:
        p.error('run as root to create disposable namespaces and TAP devices')
    if a.isolated is None:
        os.execvp('unshare',['unshare','--mount','--net','--pid','--fork','--kill-child=TERM','--mount-proc',
            '--propagation','private',sys.executable,'-B',str(Path(__file__).resolve()),*sys.argv[1:],
            '--isolated',os.readlink('/proc/self/ns/net')])
    lab(a)
