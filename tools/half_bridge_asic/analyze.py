#!/usr/bin/env python3
"""Validate the PPPoE /32 diagnostic using complete captured virtual-MAC output."""
import argparse
import json
from pathlib import Path
import re
import struct
import zlib

CLIENT = bytes.fromhex("c6336402")
SERVER = bytes.fromhex("cb007107")
CPE_LAN = bytes.fromhex("024847010001")
CUSTOMER = bytes.fromhex("024847010002")
CPE_WAN = bytes.fromhex("024847020002")
ACCESS_CONCENTRATOR = bytes.fromhex("024847020001")
SID = 0x2345
CLIENT_PORT = 42000
SERVER_PORT = 29100
LABELS = (
    "upload_before", "download_before", "upload", "download",
    "other_owner", "other_session", "upload_retired", "download_retired",
)


def checksum(data):
    if len(data) % 2:
        data += bytes(1)
    total = sum(int.from_bytes(data[i:i+2], "big") for i in range(0, len(data), 2))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return (~total) & 0xffff


def read_packet(packet, label):
    seq = LABELS.index(label)
    downstream = label.startswith("download") or label == "other_session"
    want_eth = CUSTOMER + CPE_LAN if downstream else ACCESS_CONCENTRATOR + CPE_WAN
    want_vid = 3901 if downstream else 3902
    want_kind = 0x0800 if downstream else 0x8864
    want_src, want_dst = (SERVER, CLIENT) if downstream else (CLIENT, SERVER)
    want_sport, want_dport = (SERVER_PORT, CLIENT_PORT) if downstream else (CLIENT_PORT, SERVER_PORT)
    ipoff = 18 if downstream else 26
    errors = []
    if len(packet) < ipoff + 56:
        return ["incomplete_frame"]

    _, vid, kind = struct.unpack_from("!HHH", packet, 12)
    if packet[:12] != want_eth:
        errors.append("ethernet_addresses")
    if packet[12:14] != b"\x81\x00" or vid != want_vid or kind != want_kind:
        errors.append("vlan_or_ethertype")
    if not downstream and packet[18:26] != struct.pack("!BBHHH", 0x11, 0, SID, 58, 0x21):
        errors.append("pppoe_header")

    ihl, _tos, total, ident, _frag, ttl, proto = struct.unpack_from("!BBHHHBB", packet, ipoff)
    if (ihl, total, ident, ttl, proto) != (0x45, 56, 0x4720 + seq, 63, 17):
        errors.append("ipv4_header_or_hop_count")
    if packet[ipoff+12:ipoff+20] != want_src + want_dst:
        errors.append("ipv4_addresses")
    if checksum(packet[ipoff:ipoff+20]):
        errors.append("ipv4_checksum")
    udp = packet[ipoff+20:ipoff+56]
    if struct.unpack("!HHH", udp[:6]) != (want_sport, want_dport, 36):
        errors.append("udp_ports_or_length")
    if udp[8:] != bytes((0x30 + seq,)) * 28:
        errors.append("payload")
    if udp[6:8] != bytes(2) and checksum(want_src + want_dst + b"\x00\x11\x00\x24" + udp):
        errors.append("udp_checksum")

    end = ipoff + 56
    if len(packet) not in (end, end + 4):
        errors.append("frame_length")
    elif len(packet) == end + 4 and int.from_bytes(packet[end:], "little") != zlib.crc32(packet[:end]):
        errors.append("ethernet_fcs")
    return errors


def decode(log):
    stats = re.search(r"(?m)^half_asic setup (-?\d+) install (-?\d+) retired (-?\d+)$", log)
    rc = re.search(r"(?m)^probe_rc=(\d+)$", log)
    match = re.compile(r"^half_asic (\w+) length (-?\d+) control ([0-9a-f]{8}) ([0-9a-f]{8}) hsa"
                       r"((?: [0-9a-f]{8}){13}) wire ?([0-9a-f]*)$", re.M)
    rows = {}
    for label, length, before, after, hsa, wire in match.findall(log):
        if label not in LABELS or label in rows:
            raise ValueError("Unexpected or duplicate diagnostic case")
        packet = bytes.fromhex(wire)
        length = int(length)
        if len(packet) != max(length, 0):
            raise ValueError("Captured frame length disagrees with the record")
        control = int(after, 16)
        result = sum(int(word, 16) << (32*i) for i, word in enumerate(hsa.split()))
        errors = read_packet(packet, label) if packet else []
        rows[label] = {
            "frame_bytes": length,
            "matching_identity_forward": bool(packet) and not errors,
            "frame_checks_failed": errors,
            "capture_valid": bool(control & 1 << 21),
            "capture_control_before": before,
            "capture_control_after": after,
            "l34_rewrite_indicated": bool(result & 1 << 142),
            "reason": (result >> 339) & 255,
            "destination_mask": (result >> 324) & 255,
            "egress_pppoe_action": (result >> 136) & 3,
        }
    if not stats or not rc or set(rows) != set(LABELS):
        raise ValueError("Missing diagnostic output")
    success = int(rc[1]) == 0 and stats.groups() == ("0", "0", "0")
    ordinary_absent = all(rows[name]["frame_bytes"] < 0 for name in
                          ("upload_before", "download_before", "upload_retired", "download_retired"))
    return {
        "probe_exit": int(rc[1]),
        "setup_and_retire_ok": success,
        "identity_forwarding_observed_both_directions": success and ordinary_absent and
            all(rows[name]["matching_identity_forward"] for name in ("upload", "download")),
        "unauthorized_source_identity_forwarding_observed": rows["other_owner"]["matching_identity_forward"],
        "wrong_session_identity_forwarding_observed": rows["other_session"]["matching_identity_forward"],
        "scope": "Copper virtual MAC. Absence of output does not qualify GPON isolation or prove receipt of a negative input.",
        "rows": rows,
        "direct_l34": decode_l34(log),
    }



def decode_l34(log):
    match = re.compile(r"^half_l34 (\w+) status (-?\d+) control ([0-9a-f]{8})"
                       r"((?: [0-9a-f]{8}){5})$", re.M)
    rows = {}
    for label, status, control, hsa in match.findall(log):
        if label not in LABELS or label in rows:
            raise ValueError("Unexpected or duplicate L34 diagnostic case")
        result = sum(int(word, 16) << (32*i) for i, word in enumerate(hsa.split()))
        rows[label] = {
            "fresh_result": int(status) == 0,
            "status": int(status),
            "control": control,
            "action_code": (result >> 117) & 3,
            "reason_code": (result >> 121) & 63,
            "l2_translated": bool(result & 1 << 119),
            "l3l4_translated": bool(result & 1 << 120),
            "ipv4_hex": f"{result & 0xffffffff:08x}",
            "port": (result >> 32) & 0xffff,
            "pppoe_action": (result >> 94) & 3,
            "pppoe_index": (result >> 91) & 7,
            "netif": (result >> 108) & 15,
            "egress_vlan": (result >> 96) & 4095,
            "raw_words_low_to_high": hsa.split(),
        }
    if rows and set(rows) != set(LABELS):
        raise ValueError("Missing L34 diagnostic output")
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("serial_log", type=Path)
    args = parser.parse_args()
    print(json.dumps(decode(args.serial_log.read_text()), indent=2))
