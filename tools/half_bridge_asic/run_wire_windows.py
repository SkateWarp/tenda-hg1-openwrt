#!/usr/bin/env python3
"""Boot the isolated image through local COM8 and exercise its Ethernet wire fixture."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import secrets
import subprocess
import sys
import time

import serial

from wire_peer_windows import Wire
from analyze import CLIENT, CUSTOMER


HERE = Path(__file__).resolve().parent
LOADER_BANNER = b"U-Boot 2011.12.NA-svn198"
LOADER_PROMPT = b"9601D#"
NORMAL_PROMPT = b"OpenWrt login:"
ROOT_PROMPT = b"root@OpenWrt:"
NOR_FILES = " ".join(f"/dev/mtd{i}" for i in range(6))


class Console:
    def __init__(self, name):
        self.ser = serial.Serial(port=None, baudrate=115200, timeout=0.16,
                                 write_timeout=3, xonxoff=False, rtscts=False, dsrdtr=False)
        self.ser.dtr = False
        self.ser.rts = False
        self.ser.port = name
        self.ser.open()
        self.pending = b""

    def line(self, text, delay=0.023):
        raw = text.encode("ascii") if isinstance(text, str) else text
        assert b"\r" not in raw and b"\n" not in raw
        for octet in raw:
            self.ser.write(bytes([octet]))
            time.sleep(delay)
        self.ser.write(b"\r")

    def receive(self, needles, seconds=10):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            for needle in needles:
                before, present, after = self.pending.partition(needle)
                if present:
                    self.pending = after
                    return before + present, needle
            self.pending += self.ser.read(self.ser.in_waiting or 1)
            if len(self.pending) > (1 << 22):
                raise RuntimeError("Unexpected volume of serial output")
        raise TimeoutError(f"Serial progress timed out waiting for {needles!r}")

    def shell(self, command, seconds=20):
        nonce = secrets.token_hex(6)
        start, stop = f"S{nonce}", f"E{nonce}"
        self.line(f"printf '\\n%s\\n' {start}; ({command}); printf '\\n%s:%s\\n' {stop} $?")
        header, _ = self.receive([start.encode() + b"\r\n"], seconds)
        payload, _ = self.receive([b"\r\n" + stop.encode() + b":"], seconds)
        rc, _ = self.receive([b"\r\n"], seconds)
        value = int(rc.strip())
        out = payload[:-(len(stop) + 3)].decode("ascii", errors="replace").strip()
        if value:
            raise RuntimeError(f"Board command failed ({value}) for {command.split(' ')[0]}: {out[-300:]}")
        return out

    def login(self, password):
        until = time.monotonic() + 90
        while True:
            self.line("")
            try:
                _, mark = self.receive([NORMAL_PROMPT, ROOT_PROMPT], 5)
                break
            except TimeoutError:
                if time.monotonic() >= until:
                    raise
        if mark == ROOT_PROMPT:
            return
        self.line("root", delay=0.035)
        self.receive([b"Password:"], 12)
        self.line(password, delay=0.038)
        _, mark = self.receive([ROOT_PROMPT, NORMAL_PROMPT], 12)
        if mark != ROOT_PROMPT:
            raise RuntimeError("The saved local console credential was rejected")

    def loader(self, command, seconds=9, expect_prompt=True):
        raw = command.encode("ascii")
        for char in raw:
            self.ser.write(bytes([char]))
            time.sleep(0.026)
        # The bootloader echoes each character before Enter. Verify it first.
        reply, _ = self.receive([raw], 3)
        if reply.strip() != raw:
            self.ser.write(b"\x03")
            raise RuntimeError("Loader input echo differs")
        self.ser.write(b"\r")
        if expect_prompt:
            return self.receive([LOADER_PROMPT], seconds)[0]
        return b""

    def stop_autoboot(self):
        self.receive([LOADER_BANNER], 55)
        self.receive([b"Hit any key to stop autoboot:"], 20)
        self.ser.write(b"\r")
        self.receive([LOADER_PROMPT], 8)
        self.pending = b""


def flash_hashes(conn, busybox=False):
    lead = "/bin/busybox " if busybox else ""
    raw = conn.shell(lead + "sha256sum " + NOR_FILES, 35)
    lines = re.findall(r"(?m)^[0-9a-f]{64}  /dev/mtd[0-5]$", raw.replace("\r", ""))
    if len(lines) != 6:
        raise RuntimeError("The physical flash hashes could not be read")
    return lines


def boot_trial(conn, meta):
    with (HERE / "tftp.log").open("w") as log:
        server = subprocess.Popen([sys.executable, "-u", str(HERE / "ram-tftp.py"),
                                   meta["image_sha256"]], cwd=HERE, stdout=log, stderr=subprocess.STDOUT)
        try:
            until = time.monotonic() + 8
            while not (HERE / "ram-tftp.ready").is_file():
                if time.monotonic() >= until or server.poll() is not None:
                    raise RuntimeError("The bound Ethernet TFTP server failed to start")
                time.sleep(.1)
            out = conn.loader("setenv autostart no; setenv verify yes")
            out = conn.loader("setenv netretry no; setenv ipaddr 192.168.1.3; setenv serverip 192.168.1.7")
            out = conn.loader("tftp 81000000 hg1v3ram.uimg", 45)
            if f"Bytes transferred = {meta['image_bytes']}".encode() not in out or server.wait(timeout=12):
                raise RuntimeError("Stock loader TFTP transfer did not verify")
        finally:
            if server.poll() is None:
                server.terminate()
                server.wait(timeout=5)
    crc = conn.loader(f"crc32 81000000 {meta['image_bytes']:x}")
    if not re.search(rb"==>\s*" + meta["image_crc32"].encode(), crc, re.I):
        raise RuntimeError("Stock loader CRC does not match the build")
    desc = conn.loader("iminfo 81000000")
    if b"Verifying Checksum ... OK" not in desc or b"HG1 half bridge ASIC RAM" not in desc:
        raise RuntimeError("Stock loader uImage validation failed")
    conn.loader("setenv bootargs console=ttyS0,115200 rdinit=/init panic=5")
    print("Stock loader verified the full Ethernet transfer and RAM image CRC.", flush=True)
    conn.loader("bootm 81000000", expect_prompt=False)
    boot, _ = conn.receive([b"HG1_RAM_CONSOLE_READY"], 85)
    (HERE / "ramboot.log").write_bytes(boot)
    if b"HG1_V3_MTD_READ_ONLY" not in boot or b"Kernel panic" in boot:
        raise RuntimeError("The diagnostic boot did not prove NOR protection")


def fixture_state(conn):
    return conn.shell("/bin/busybox grep -E '^(half_asic|engine_enabled|gpon_inhibited|owners|installs|removals|hits_now|hits_seen)' /proc/flowdump")


def measure_wire_rate(adapter, direction, rate, entry):
    command = [str(HERE / "HalfBridgeWireRate.exe"), direction, str(rate), adapter, entry]
    result = subprocess.run(command, capture_output=True, text=True, timeout=15)
    sample = json.loads(result.stdout)
    sample["entry"] = entry
    sample["exit"] = result.returncode
    if result.stderr:
        sample["capture_error"] = result.stderr.strip()
    print(f"{sample['direction']} {entry} {rate} Mbit/s target, "
          f"{sample['received_unique']}/{sample['sent']} packets, "
          f"{sample['received_mbps']:.1f} Mbit/s received", flush=True)
    return sample


def exercise(conn, wire, proof, rate_adapter=None):
    def switch(action):
        conn.shell(f"echo 'z wire {action}' > /proc/flowdump")
        proof["states"][action] = fixture_state(conn)

    def replay(*names):
        for label in names:
            proof["cases"][label] = wire.case(label)

    conn.shell("test -e /sys/firmware/devicetree/base/openwrt,hg1-half-asic-test")
    conn.shell("test \"$(/bin/busybox cat /proc/sys/net/ipv4/ip_forward)\" = 0")
    conn.shell("/bin/busybox ip link set eth0 up")
    conn.shell("/bin/busybox sleep 2; test \"$(/bin/busybox cat /sys/class/net/eth0/carrier)\" = 1")
    proof["cpu_forwarding"] = False
    try:
        switch("prepare")
        replay("upload_before", "download_before")
        switch("install")
        replay("upload", "download", "other_owner", "other_session")
        proof["owner_bit_controls"] = {}
        for bit in [47] + list(range(47)):
            if bit == 40:
                continue  # the group bit would not be a valid unicast source
            different = bytearray(CUSTOMER)
            different[5 - bit // 8] ^= 1 << (bit % 8)
            sample = wire.case("other_owner", source_mac=bytes(different), count=1)
            proof["owner_bit_controls"][str(bit)] = sample
        proof["owner_ipv4_controls"] = {}
        for bit in [31] + list(range(31)):
            address = bytearray(CLIENT)
            address[3 - bit // 8] ^= 1 << (bit % 8)
            if address[0] >= 224:
                continue
            sample = wire.case("other_owner", source_mac=CUSTOMER, source_ip=bytes(address), count=1)
            proof["owner_ipv4_controls"][str(bit)] = sample
        mac_high = bytes([CUSTOMER[0] ^ 0x80]) + CUSTOMER[1:]
        ip_high = bytes([CLIENT[0] ^ 0x80]) + CLIENT[1:]
        proof["late_repeats"] = {
            "mac_high": wire.case("other_owner", source_mac=mac_high),
            "ipv4_high": wire.case("other_owner", source_mac=CUSTOMER, source_ip=ip_high),
            "both_changed": wire.case("other_owner", source_mac=mac_high, source_ip=ip_high),
        }
        proof["states"]["after_packets"] = fixture_state(conn)
        proof["owner_recheck"] = wire.case("upload")
        if rate_adapter:
            proof["throughput"] = []
            for direction in ("up", "down"):
                for rate in (250, 500, 700, 850, 935):
                    proof["throughput"].append(measure_wire_rate(rate_adapter, direction, rate, "active"))
            proof["states"]["after_rate"] = fixture_state(conn)
        switch("clear")
        replay("upload_retired", "download_retired")
        if rate_adapter:
            for direction in ("up", "down"):
                proof["throughput"].append(measure_wire_rate(rate_adapter, direction, 100, "retired"))
    finally:
        switch("stop")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--adapter-guid", required=True)
    parser.add_argument("--serial", default="COM8")
    parser.add_argument("--capture-check", action="store_true")
    parser.add_argument("--throughput", action="store_true")
    args = parser.parse_args()
    wire = Wire(args.adapter_guid, HERE)
    if args.capture_check:
        print("Npcap opened and filtered the exact wired adapter.")
        wire.close()
        return
    password = sys.stdin.buffer.readline().rstrip(b"\r\n")
    if not password:
        raise RuntimeError("Local console credential is unavailable")
    meta = json.loads((HERE / "build.json").read_text())
    data = (HERE / "hg1v3ram.uimg").read_bytes()
    assert len(data) == meta["image_bytes"] and hashlib.sha256(data).hexdigest() == meta["image_sha256"]
    proof = {"hardware": "Tenda HG1 RTL9602C", "images": meta, "cases": {}, "states": {}}
    phase = "idle"
    conn = Console(args.serial)
    try:
        conn.login(password)
        conn.shell("test \"$(cat /tmp/sysinfo/board_name)\" = tenda,hg1")
        optical = conn.shell("awk '/^(los|onu_state): /{print $1,$2}' /proc/gpon_health")
        if "los: 1" not in optical or "onu_state: 1" not in optical:
            raise RuntimeError("The HG1 must be offline with fiber disconnected")
        before = flash_hashes(conn)
        proof["preflight_wan"] = conn.shell("uci -q get network.wan.proto")
        (HERE / "nor-before.sha256").write_text("\n".join(before) + "\n")
        print("HG1 identified on COM8. Optical signal absent. Starting the read-only RAM bench.", flush=True)
        phase = "restarting"
        conn.line("/bin/busybox reboot")
        conn.stop_autoboot()
        phase = "loader"
        boot_trial(conn, meta)
        phase = "lab"
        conn.line("")
        conn.receive([b"~ # ", b"# "], 12)
        exercise(conn, wire, proof, args.adapter_guid if args.throughput else None)
        for label, case in proof["cases"].items():
            valid = sum(1 for f in case["egress"] if not f["check_errors"])
            print(f"{label}: {valid}/{case['transmitted']} exact egress frames", flush=True)
        after = flash_hashes(conn, busybox=True)
        proof["protected_regions_equal_in_ram"] = before == after
        if before != after:
            raise RuntimeError("Protected NOR digest changed")
    finally:
        try:
            if phase == "lab":
                conn.line("/bin/busybox reboot -f -n")
                conn.receive([LOADER_BANNER], 45)
                # Do not submit any console input while U-Boot can still be stopped.
                time.sleep(18)
                conn.login(password)
                back = conn.shell("test \"$(cat /tmp/sysinfo/board_name)\" = tenda,hg1; uci -q get network.wan.proto")
                proof["saved_wan_on_return"] = back
                proof["protected_regions_equal_after_return"] = before == flash_hashes(conn)
                if not proof["protected_regions_equal_after_return"]:
                    raise RuntimeError("The final protected NOR readback differs")
                print("Returned to installed firmware. Saved WAN protocol " + back, flush=True)
            elif phase == "loader":
                # At the original prompt a reset restores the saved environment.
                conn.loader("reset", expect_prompt=False)
        finally:
            conn.ser.close()
            wire.close()
            (HERE / "wire-result.json").write_text(json.dumps(proof, indent=2) + "\n")


if __name__ == "__main__":
    main()
