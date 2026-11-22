"""Capture the QEMU SIP call on both TAPs or reproduce its packet_capture report offline."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct


TAPS = {'test-lan': (), 'test-voice': (40,)}
SIGNALING = ['REGISTER', '200 REGISTER', 'INVITE', '200 INVITE', 'ACK', 'BYE', '200 BYE']
SSRC = {'lan_to_provider': 123, 'provider_to_lan': 456, 'unconfigured_sender': 789}


def qemu_filters(directory):
    """Attach a QEMU packet capture to each TAP backend, in both directions."""
    args = []
    for tap in TAPS:
        backend = tap.split('-', 1)[1]
        path = str((directory / (tap + '.pcap')).resolve()).replace(',', ',,')
        args.extend(['-object', f'filter-dump,id=cap_{backend},netdev={backend},file={path},maxlen=65535'])
    return args


def udp_frames(path):
    with path.open('rb') as f:
        header = f.read(24)
        magic = {b'\xd4\xc3\xb2\xa1': '<', b'\xa1\xb2\xc3\xd4': '>',
                 b'\x4d\x3c\xb2\xa1': '<', b'\xa1\xb2\x3c\x4d': '>'}
        endian = magic.get(header[:4])
        if len(header) != 24 or endian is None or struct.unpack_from(endian+'I', header, 20)[0] != 1:
            raise ValueError('Expected an Ethernet pcap in ' + str(path))
        while True:
            header = f.read(16)
            if not header:
                break
            if len(header) != 16:
                raise ValueError('Truncated pcap header')
            size, original = struct.unpack_from(endian+'II', header, 8)
            if not 14 <= size <= 65535 or size != original:
                raise ValueError('Incomplete Ethernet frame')
            frame = f.read(size)
            if len(frame) != size:
                raise ValueError('Truncated Ethernet frame')
            proto, offset, tags = int.from_bytes(frame[12:14], 'big'), 14, []
            while proto in (0x8100, 0x88a8):
                tag, proto = struct.unpack_from('!HH', frame, offset)
                tags.append(tag & 4095)
                offset += 4
            if proto != 0x0800 or len(frame) < offset + 20 or frame[offset+9] != 17:
                continue
            start = offset + 4*(frame[offset] & 15)
            end = offset + int.from_bytes(frame[offset+2:offset+4], 'big')
            if start < offset+20 or start+8 > end or end > size:
                raise ValueError('Truncated IPv4/UDP header')
            length = int.from_bytes(frame[start+4:start+6], 'big')
            if length < 8 or start+length > end:
                raise ValueError('Truncated UDP datagram')
            yield tuple(tags), frame[start+8:start+length]


def summarize(directory, report):
    out = {}
    for tap, expected_tags in TAPS.items():
        signaling = []
        packets = {name: [] for name in SSRC}
        for tags, data in udp_frames(directory / (tap+'.pcap')):
            if data.startswith((b'REGISTER ', b'INVITE ', b'ACK ', b'BYE ', b'SIP/2.0 200 OK')):
                header = data.partition(b'\r\n\r\n')[0]
                if not re.search(rb'^Call-ID: hg1-local-(reg|call)\r?$', header, re.M | re.I):
                    continue
                sequence = re.search(rb'^CSeq: [0-9]+ (REGISTER|INVITE|ACK|BYE)\r?$', header, re.M | re.I)
                if not sequence:
                    raise ValueError('Unrecognized SIP CSeq on ' + tap)
                method = sequence[1].decode('ascii').upper()
                if data.startswith(b'SIP/2.0 '):
                    method = '200 ' + method
                elif not data.startswith(method.encode() + b' '):
                    raise ValueError('SIP method differs from CSeq on ' + tap)
                signaling.append(method)
            elif len(data) == 172 and data[:2] == b'\x80\x00':
                ssrc = int.from_bytes(data[8:12], 'big')
                for name, wanted in SSRC.items():
                    if ssrc == wanted:
                        packets[name].append(data)
                        break
                else:
                    continue
            else:
                continue
            if tags != expected_tags:
                raise ValueError('Unexpected VLAN stack on ' + tap)
        if signaling != SIGNALING:
            raise ValueError('Incomplete or unexpected SIP dialog on ' + tap)
        row = {'vlans': list(expected_tags) or [None], 'signaling': signaling}
        for name, frames in packets.items():
            if name == 'unconfigured_sender':
                if len(frames) != (1 if tap == 'test-voice' else 0):
                    raise ValueError('Unauthorized sender control failed on ' + tap)
            else:
                media = report['media'][name]
                if (len(frames) != media['rtp_packets'] or len(set(frames)) != media['unique_packets']
                        or hashlib.sha256(b''.join(frames)).hexdigest() != media['received_rtp_sha256']):
                    raise ValueError('Captured RTP differs from the receiving endpoint on ' + tap)
            row[name+'_rtp_frames'] = len(frames)
        out[tap] = row
    return out


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', required=True, type=Path,
                        help='Directory containing test-lan.pcap and test-voice.pcap')
    parser.add_argument('--report', required=True, type=Path, help='sip-proxy.json from the same call')
    args = parser.parse_args()
    report = json.loads(args.report.read_text())
    result = summarize(args.directory, report)
    if 'packet_capture' in report and result != report['packet_capture']:
        raise SystemExit('Capture does not match the published report')
    print(json.dumps(result, indent=2))
