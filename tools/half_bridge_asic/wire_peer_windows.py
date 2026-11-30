#!/usr/bin/env python3
"""Send isolated PPPoE /32 test frames through a wired HG1 using Windows Npcap."""
import ctypes as C
import os
from pathlib import Path
import struct
import time

from analyze import (
    ACCESS_CONCENTRATOR, CLIENT, CLIENT_PORT, CPE_LAN, CPE_WAN, CUSTOMER,
    LABELS, SERVER, SERVER_PORT, SID, checksum, read_packet,
)

OTHER = bytes.fromhex("024847010009")
TPID = b"\x81\x00"


class Stamp(C.Structure):
    _fields_ = [("sec", C.c_int32), ("usec", C.c_int32),
                ("caplen", C.c_uint32), ("length", C.c_uint32)]


class Program(C.Structure):
    _fields_ = [("length", C.c_uint32), ("instructions", C.c_void_p)]


def downstream(label):
    return label.startswith("download") or label == "other_session"


def fixture(label, source_mac=None, source_ip=None):
    seq = LABELS.index(label)
    down = downstream(label)
    if down:
        eth = CPE_WAN + ACCESS_CONCENTRATOR + struct.pack("!HHH", 0x8100, 3902, 0x8864)
        eth += struct.pack("!BBHHH", 0x11, 0, SID + (label == "other_session"), 58, 0x21)
        src, dst, sport, dport = SERVER, CLIENT, SERVER_PORT, CLIENT_PORT
    else:
        eth = CPE_LAN + (source_mac or (OTHER if label == "other_owner" else CUSTOMER))
        eth += struct.pack("!HHH", 0x8100, 3901, 0x0800)
        src, dst, sport, dport = source_ip or CLIENT, SERVER, CLIENT_PORT, SERVER_PORT
    ip = struct.pack("!BBHHHBBH", 0x45, 0, 56, 0x4720 + seq, 0x4000, 64, 17, 0) + src + dst
    ip = ip[:10] + struct.pack("!H", checksum(ip)) + ip[12:]
    udp = struct.pack("!HHHH", sport, dport, 36, 0) + bytes((0x30 + seq,)) * 28
    udp_check = checksum(src + dst + b"\x00\x11\x00\x24" + udp)
    return eth + ip + udp[:6] + struct.pack("!H", udp_check or 0xffff) + udp[8:]


def record(stream, packet, stamp):
    stream.write(struct.pack("<IIII", stamp.sec, stamp.usec, len(packet), stamp.length))
    stream.write(packet)


class Wire:
    def __init__(self, guid, directory):
        self.library_directory = os.add_dll_directory(r"C:\Windows\System32\Npcap")
        self.dll = C.CDLL(r"C:\Windows\System32\Npcap\wpcap.dll")
        ptr = C.c_void_p
        self.open_live = self.function("pcap_open_live", ptr, C.c_char_p,
                                       C.c_int, C.c_int, C.c_int, C.c_char_p)
        self.next_ex = self.function("pcap_next_ex", C.c_int, ptr,
                                     C.POINTER(C.POINTER(Stamp)), C.POINTER(ptr))
        self.send = self.function("pcap_sendpacket", C.c_int, ptr, C.c_char_p, C.c_int)
        self.close_port = self.function("pcap_close", None, ptr)
        bpf = self.function("pcap_compile", C.c_int, ptr, C.POINTER(Program),
                            C.c_char_p, C.c_int, C.c_uint32)
        install = self.function("pcap_setfilter", C.c_int, ptr, C.POINTER(Program))
        release = self.function("pcap_freecode", None, C.POINTER(Program))
        setmin = self.function("pcap_setmintocopy", C.c_int, ptr, C.c_int)
        set_nonblocking = self.function("pcap_setnonblock", C.c_int, ptr, C.c_int, C.c_char_p)
        self.tx = self.rx = self.capture = None
        try:
            device = ("\\Device\\NPF_{" + guid.strip("{}").upper() + "}").encode("ascii")
            self.rx = self.open_device(device)
            self.tx = self.open_device(device)
            if set_nonblocking(self.rx, 1, C.create_string_buffer(512)) != 0:
                raise OSError("Npcap nonblocking capture")
            if setmin(self.rx, 1) != 0:
                raise OSError("Npcap setmintocopy")
            endpoints = " or ".join(f"ether host {a.hex(':')}" for a in
                                      (CPE_LAN, CPE_WAN, CUSTOMER, ACCESS_CONCENTRATOR, OTHER))
            expression = f"len <= 128 and ({endpoints})"
            filt = Program()
            if bpf(self.rx, C.byref(filt), expression.encode("ascii"), 1, 0xffffffff) != 0:
                raise OSError("Npcap compile filter")
            try:
                if install(self.rx, C.byref(filt)) != 0:
                    raise OSError("Npcap install filter")
            finally:
                release(C.byref(filt))
            self.capture = (Path(directory) / "half-bridge-wire.pcap").open("wb")
            self.capture.write(struct.pack("<IHHIIII", 0xa1b2c3d4, 2, 4, 0, 0, 65535, 1))
        except BaseException:
            self.close()
            raise

    def function(self, name, result, *arguments):
        entry = getattr(self.dll, name)
        entry.restype = result
        entry.argtypes = arguments
        return entry

    def open_device(self, device):
        error = C.create_string_buffer(512)
        handle = self.open_live(device, 65535, 1, 25, error)
        if not handle:
            raise OSError(error.value.decode("ascii", errors="replace"))
        return handle

    def close(self):
        if self.capture:
            self.capture.close()
        for handle in (self.rx, self.tx):
            if handle:
                self.close_port(handle)
        self.library_directory.close()

    def case(self, label, *, source_mac=None, source_ip=None, count=4):
        sent = fixture(label, source_mac, source_ip)
        expected_mac = (CUSTOMER + CPE_LAN if downstream(label)
                        else ACCESS_CONCENTRATOR + CPE_WAN)
        pcap_header, packet_data = C.POINTER(Stamp)(), C.c_void_p()
        observed = {"transmitted": 0, "local_tx_captures": 0, "egress": []}
        for _ in range(count):
            if self.send(self.tx, sent, len(sent)) != 0:
                raise OSError("Npcap send")
            observed["transmitted"] += 1
            until = time.monotonic() + 0.18
            while time.monotonic() < until:
                status = self.next_ex(self.rx, C.byref(pcap_header), C.byref(packet_data))
                if status == 0:
                    time.sleep(0.004)
                    continue
                if status != 1:
                    raise OSError("Npcap capture")
                frame = C.string_at(packet_data, pcap_header.contents.caplen)
                record(self.capture, frame, pcap_header.contents)
                if frame == sent:
                    observed["local_tx_captures"] += 1
                if not frame.startswith(expected_mac):
                    continue

                tag_present = frame[12:14] == TPID
                verified = frame
                if not tag_present:
                    vid = 3901 if downstream(label) else 3902
                    verified = frame[:12] + TPID + struct.pack("!H", vid) + frame[12:]
                observed["egress"].append({
                    "bytes": len(frame), "vlan_tag_captured": tag_present,
                    "check_errors": read_packet(verified, label), "hex": frame.hex(),
                })
        self.capture.flush()
        return observed
