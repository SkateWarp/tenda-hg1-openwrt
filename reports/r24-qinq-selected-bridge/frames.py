"""Send and receive numbered synthetic Ethernet frames on two private peer interfaces."""
import collections
import json
from pathlib import Path
import socket
import struct
import sys
import time

MARK = b"R24wirecheck"
Q = 0x8100
AD = 0x88a8
GROUP = (bytes.fromhex("020000000002"), bytes.fromhex("01005e123456"),
         bytes.fromhex("333300001234"), bytes.fromhex("ffffffffffff"))
SOURCE = bytes.fromhex("020000000001")


def encode(number, tags, direction):
    body = MARK + direction.encode("ascii") + struct.pack("!H", number)
    body += bytes([number & 255]) * (75 + number % 4 * 167)
    return (GROUP[number % len(GROUP)] + SOURCE
            + b"".join(struct.pack("!HH", proto, tci) for proto, tci in tags)
            + struct.pack("!H", 0x88b5) + body)


def cases(direction):
    pairs = []

    def add(original, expected):
        number = len(pairs)
        pairs.append((encode(number, original, direction),
                      None if expected is None else encode(number, expected, direction)))

    for customer in (401, 402):
        for bits in range(16):
            customer_tag = (Q, bits << 12 | customer)
            if direction == "down":
                add([(AD, (15 - bits) << 12 | 801), customer_tag], [customer_tag])
            else:
                add([customer_tag], [(AD, 5 << 13 | 801), customer_tag])

    if direction == "down":
        add([(AD, 801), (Q, 403)], None)  # Unselected sibling
        add([(AD, 802), (Q, 401)], None)
        add([(Q, 801), (Q, 401)], None)
        add([(AD, 801), (AD, 401)], None)
        add([(AD, 801), (Q, 401), (Q, 9)], None)
    else:
        add([(Q, 403)], None)
        add([(Q, 100)], None)   # Routed PPPoE VLAN
        add([(AD, 801), (Q, 401)], None)
        add([(Q, 802), (Q, 401)], None)
        add([], None)
    return pairs


def receive(dev, direction, directory):
    # AUXDATA reconstructs a TPID/TCI stripped by the receiving virtual NIC.
    sock = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(3))
    sock.setsockopt(socket.SOL_PACKET if hasattr(socket, "SOL_PACKET") else 263, 8, 1)
    sock.bind((dev,0))
    sock.settimeout(0.15)
    expected = collections.Counter(b for a,b in cases(direction) if b is not None)
    actual = collections.Counter()
    (directory / (direction + ".ready")).touch()
    deadline = time.monotonic() + 20
    quiet_end = None
    while time.monotonic() < deadline:
        if quiet_end is None and (directory/(direction+".sent")).exists():
            quiet_end = time.monotonic() + 2.0
        if quiet_end is not None and time.monotonic() >= quiet_end:
            break
        try:
            packet, anc, _, addr = sock.recvmsg(4096, 128)
        except socket.timeout:
            continue
        if addr[2] == socket.PACKET_OUTGOING or MARK + direction.encode("ascii") not in packet:
            continue
        for level, kind, value in anc:
            if level == 263 and kind == 8 and len(value) >= 20:
                status, size, snaplen, mac, network, tci, tpid = struct.unpack("IIIHHHH",value[:20])
                if status & 16:
                    packet = packet[:12] + struct.pack("!HH",tpid if status & 64 else Q,tci) + packet[12:]
        actual[packet] += 1
    missing = expected - actual
    extra = actual - expected
    evidence = {"sent":len(cases(direction)), "expected":sum(expected.values()),
                "received":sum(actual.values()), "missing":sum(missing.values()),
                "unexpected_or_duplicate":sum(extra.values()), "quiet_seconds":2,
                "negative_controls": sum(b is None for a,b in cases(direction))}
    for label,records in (("first_missing",missing), ("first_unexpected",extra)):
        if records:
            pkt=next(iter(records))
            evidence[label] = {"header":pkt[:26].hex(),"bytes":len(pkt)}
    (directory/(direction+".json")).write_text(json.dumps(evidence,indent=2)+"\n")
    return not missing and not extra and quiet_end is not None


def send(dev, direction, directory):
    sock = socket.socket(socket.AF_PACKET,socket.SOCK_RAW)
    sock.bind((dev,0))
    for tx,expected in cases(direction):
        sock.send(tx)
        time.sleep(.014)
    (directory/(direction+".sent")).touch()


if __name__ == "__main__":
    role, name, direction, target = sys.argv[1:5]
    if role == "rx":
        sys.exit(0 if receive(name,direction,Path(target)) else 1)
    send(name,direction,Path(target))
