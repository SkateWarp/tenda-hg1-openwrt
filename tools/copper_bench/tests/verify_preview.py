"""Compare read-only Windows previews with actual archived and independent frame oracles."""
import argparse
import base64
import hashlib
import ipaddress
import json
import re
import struct
import subprocess
import uuid
from pathlib import Path

LEGACY_SHA256 = "532a9da5a359efe85ef0d85c8a0700ed5033b9ebab1684d0171ec234655937f8"
PAYLOAD = 1452


def checksum(data):
    acc = sum(struct.unpack("!%dH" % (len(data) // 2), data))
    while acc >> 16:
        acc = (acc & 65535) + (acc >> 16)
    return ~acc & 65535


def address(value):
    return ipaddress.IPv4Address(value).packed


def independent_template(down, lane, sid):
    side = 2 if down else 1
    dst = 2 if down else 1
    src = 1 if down else 2
    eth = bytes([2, 72, 71, side, 0, dst, 2, 72, 71, side, 0, src])
    eth += struct.pack("!HHH", 0x8100, 3902 if down else 3901, 0x8864 if down else 0x0800)
    if down:
        eth += struct.pack("!BBHHH", 0x11, 0, sid, 1494, 0x0021)
    client, translated, server = map(address, ["192.0.2.2", "198.51.100.2", "203.0.113.7"])
    source, dest = (server, translated) if down else (client, server)
    ip = bytearray(struct.pack("!BBHHHBBH4s4s", 0x45, 0, 1492, 7, 0x4000, 64, 6, 0, source, dest))
    struct.pack_into("!H", ip, 10, checksum(ip))
    port = (42019 if down else 42018) - lane * 2
    tcp = struct.pack("!HHIIHHHH", 29100 if down else port, port if down else 29100,
                      0, 1, 0x5018, 65535, 0, 0)
    payload = struct.pack("!III", 0x48475350, 0x48473100 + lane, 0)
    payload += bytes((17 * i + 3) & 255 for i in range(12, PAYLOAD))
    return bytes(eth + ip + tcp + payload)


def sample(template, index, kind, down):
    frame = bytearray(template)
    if kind == "unused":
        struct.pack_into("!H", frame, 14, 3999)
    ip = 26 if down else 18
    tcp = ip + 20
    struct.pack_into("!I", frame, tcp + 4, index * PAYLOAD + 1)
    struct.pack_into("!I", frame, tcp + 28, index)
    pseudo = bytes(frame[ip + 12:ip + 20]) + struct.pack("!BBH", 0, 6, len(frame) - tcp)
    struct.pack_into("!H", frame, tcp + 16, checksum(pseudo + frame[tcp:]))
    return hashlib.sha256(frame).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("probe", type=Path)
    parser.add_argument("legacy", type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    paths = [str(p.resolve()) for p in [args.exe, args.probe, args.legacy]]
    exe, probe, legacy = paths
    assert hashlib.sha256(Path(legacy).read_bytes()).hexdigest() == LEGACY_SHA256

    def run(command, rc=0):
        result = subprocess.run(command, capture_output=True, text=True, timeout=15)
        assert result.returncode == rc, (command[2:4], result.returncode, result.stderr)
        return result.stdout

    preview = [probe, "preview", exe]
    rows = run(preview + ["--list"]).splitlines()
    adapters = [line.split("\t", 1)[0] for line in rows]
    assert adapters and all(uuid.UUID(guid) for guid in adapters), "An enumerable Windows Ethernet adapter is required"
    cases = []
    for down in [False, True]:
        direction = "down" if down else "up"
        for lane, rate, sid, batch in [
                (0, 50, 1, 32), (1, 200, 0xa53a, 128), (2, 400, 65535, 256), (3, 935, 256, 512),
                (0, 930, 1, 256), (1, 465, 0x9bba, 512), (2, 200, 1, 256), (3, 232, 0xbeef, 512)]:

            template = independent_template(down, lane, sid)
            archive = base64.b64decode(run([probe, "legacy", legacy, direction, str(lane), str(sid)]), validate=False)
            assert archive == template, (direction, lane, "archived template")
            for kind in ["test", "unused"]:
                fields = [direction, str(rate), str(sid), str(lane), kind, str(batch)]
                output = run(preview + ["--preview", "--nic", adapters[0]] + fields).splitlines()
                header = dict(field.split("=", 1) for field in output[0].split())
                count = rate * 1_000_000 * 3 // (PAYLOAD * 8)
                assert (header["adapter"].lower(), int(header["frames"]), int(header["transmitted"]), int(header["batch"])) == (adapters[0].lower(), count, 0, batch)
                assert [int(header[k]) for k in ["rate_mbps", "sid", "lane", "seconds", "payload_size", "nonce", "vlan"]] == [rate, sid, lane, 3, PAYLOAD, 0x48473100+lane, 3999 if kind == "unused" else (3902 if down else 3901)]
                assert len(output) == 6
                for line, index in zip(output[1:], [0, 1, 255, 256, count - 1]):
                    match = re.fullmatch(r"index=(\d+) bytes=(\d+) sha256=([a-f0-9]{64})", line)
                    assert match and (int(match[1]), int(match[2]), match[3]) == (index, len(template), sample(template, index, kind, down))
                cases.append(dict(direction=direction, lane=lane, rate_mbps=rate, kind=kind, batch=batch, frames=count))
    fields = ["up", "200", "1", "0", "test", "256"]
    run([exe], 2)
    run([exe, "up", "200", "1", "0", "0", "test", "256"], 2)
    run(preview+["--preview", "--nic", "not-a-guid"]+fields, 2)
    run(preview+["--preview", "--nic", str(uuid.UUID(int=0))]+fields, 2)
    run(preview+["--preview", "--nic", adapters[0]]+["up", "936", "1", "0", "test", "256"], 2)
    # A second local selection, when available, must produce exactly the same frame bytes.
    if len(adapters) > 1:
        for nic in adapters[:2]:
            data = run(preview+["--preview", "--nic", nic]+fields).splitlines()
            if nic == adapters[0]:
                first = data
            else:
                assert first[1:] == data[1:] and first[0] != data[0]
    result = dict(qualified="read-only preview", list_succeeded=True, adapters_tested=min(2,len(adapters)),
                  cases=cases, full_frame_digests=len(cases)*5, independent_and_archived_templates_matched=True,
                  capture_libraries_loaded=False, transmitted_frames=0, unusable_input_checks=5,
                  original_executable_sha256=LEGACY_SHA256)
    if args.report:
        args.report.write_text(json.dumps(result, indent=2)+"\n", encoding="utf-8")
    print(f"{len(cases)} previews, {len(cases)*5} full-frame digests, zero transmitted frames")


if __name__ == "__main__":
    main()
