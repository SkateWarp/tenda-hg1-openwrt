#!/usr/bin/env python3
"""Exercise the passive VLAN observer in a Malta guest on private loopback UDP."""
import argparse
import json
import socket
import struct
import sys
import tarfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "overlay/tools/tenda-hg1"))
from qemu_control import VM, inputs


def emit(peer, port, count, tags):
    frame = bytes.fromhex("020000000001020000000002")
    for index, vid in enumerate(tags):
        protocol = 0x88A8 if index == 0 and len(tags) == 2 else 0x8100
        frame += struct.pack("!HH", protocol, vid)
    frame = (frame + bytes.fromhex("88b5")).ljust(96, b"\0")
    for _ in range(count):
        assert peer.sendto(frame, ("127.0.0.1", port)) == len(frame)
        time.sleep(0.025)


def exercise(vm, peer, port, omit_membership):
    vm.boot()
    vm.run("mkdir /tmp/vlab && cd /tmp/vlab && tar xf /dev/vdc")
    vm.run("for i in $(seq 1 120); do pidof uhttpd >/dev/null && break; sleep 1; done; "
           "pidof uhttpd >/dev/null", timeout=150)
    vm.run("ifdown lan; ip link set dev eth0 nomaster; "
           "echo 1 > /proc/sys/net/ipv6/conf/eth0/disable_ipv6 && ip link set dev eth0 up")
    for vid in ([200] if omit_membership else [69, 200]):
        name = f"fixture{vid}"
        vm.run(f"ip link add link eth0 name {name} type vlan id {vid} && "
               f"echo 1 > /proc/sys/net/ipv6/conf/{name}/disable_ipv6 && ip link set dev {name} up")
    emit(peer, port, 10, [333])
    vm.run("cd /tmp/vlab && sh observe-service-vlans.sh eth0 12 69 200 300 400 401 > measured.txt &")
    vm.run('for i in $(seq 1 4); do grep -q "^ready=1" /tmp/vlab/measured.txt && break; sleep 1; done; '
           'grep -q "^ready=1" /tmp/vlab/measured.txt')
    for count, tags in [(7, [69]), (3, [200]), (2, [400, 300]), (2, []), (11, [333])]:
        emit(peer, port, count, tags)
    vm.run("/tmp/vlab/fixture --tx-only eth0")
    vm.run('for i in $(seq 1 20); do grep -q "^census=after" /tmp/vlab/measured.txt && break; '
           'sleep 1; done; grep -q "^observer=complete" /tmp/vlab/measured.txt')
    return vm.run("cat /tmp/vlab/measured.txt").replace("\r", "")


def verify(out, omit_membership):
    frames, logical, sockets = {}, {}, {}
    for line in out.splitlines():
        if not line.startswith(("position=", "logical=", "socket=")):
            continue
        row = dict(field.split("=", 1) for field in line.split())
        if "position" in row:
            key = (row.pop("position"), int(row.pop("vid")))
            frames[key] = {k: int(v) for k, v in row.items()}
        elif "socket" in row:
            layer = row.pop("socket")
            sockets[layer] = {k: int(v) for k, v in row.items()}
        elif row.get("interface") == "fixture200":
            logical[row["logical"]] = row

    rx69 = 0 if omit_membership else 7
    expected = {("outer", 69): (rx69, 2), ("outer", 200): (3, 5), ("outer", 400): (2, 4),
                ("inner", 300): (2, 4), ("untagged", -1): (2, 3)}
    for key in [(layer, vid) for layer in ("outer", "inner") for vid in (69, 200, 300, 400, 401)] + [("untagged", -1)]:
        row = frames[key]
        rx, tx = expected.get(key, (0, 0))
        assert (row["rx_frames"], row["tx_frames"]) == (rx, tx), (key, row)
        assert row["rx_aux_outer"] == (0 if key[0] == "untagged" else rx), (key, row)
        assert row["tx_aux_outer"] == 0, (key, row)
    for layer, total in (("outer", 21 + rx69), ("inner", 6)):
        assert sockets[layer] == {"matched": total, "sampled": total, "socket_drops": 0}, sockets
    assert logical["before"]["ifindex"] == logical["after"]["ifindex"]
    assert int(logical["after"]["rx_packets"]) - int(logical["before"]["rx_packets"]) == 3
    assert "census=before state=unavailable" in out and "census=after state=unavailable" in out
    return dict(vlan69_rx_filter_membership=not omit_membership,
                frames=[dict(position=k[0], vid=k[1], **v) for k, v in frames.items()],
                sockets=sockets, absent_comparison_vid=401, unselected_injected_vid=333,
                unselected_frames_during_observation=20, sender_frame_octets=96,
                vlan200_logical_rx_delta=3, physical_or_isp_access=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("kernel", "rootfs", "reader", "sender", "output"):
        parser.add_argument("--" + arg, required=True, type=Path)
    parser.add_argument("--omit-vid69-membership", action="store_true",
                        help="Exercise the virtual NIC's VLAN receive filtering")
    args = parser.parse_args()
    disk, overlay, report = inputs(args.kernel, args.output, args.rootfs, 0x1a0000)
    media = args.output / "tools.tar"
    with tarfile.open(media, "w") as archive:
        archive.add(args.reader, arcname="vlan-delivery")
        archive.add(args.sender, arcname="fixture")
        archive.add(ROOT / "tools/observe-service-vlans.sh", arcname="observe-service-vlans.sh")

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
        peer.bind(("127.0.0.1", 0))
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as slot:
            slot.bind(("127.0.0.1", 0))
            port = slot.getsockname()[1]
        network = ["-drive", f"file={media},if=none,format=raw,readonly=on,id=tools",
                   "-device", "virtio-blk-pci,drive=tools", "-netdev",
                   f"socket,id=lab,udp=127.0.0.1:{peer.getsockname()[1]},localaddr=127.0.0.1:{port}",
                   "-device", "virtio-net-pci,netdev=lab,mac=02:00:00:00:00:01,romfile="]
        vm = VM(args.kernel, disk, args.output / "boot", overlay, network=network)
        try:
            out = exercise(vm, peer, port, args.omit_vid69_membership)
        finally:
            vm.close()
    report.update(status="PASS", **verify(out, args.omit_vid69_membership))
    (args.output / "receipt.json").write_text(json.dumps(report, indent=2) + "\n")
    print("Passed the tagged, QinQ, untagged, logical VLAN and negative controls.")


if __name__ == "__main__":
    main()
