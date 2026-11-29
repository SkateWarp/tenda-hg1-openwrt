#!/usr/bin/env python3
"""Exercise the half-bridge source check with fresh Ethernet neighbors on Linux."""
import json
import os
from pathlib import Path
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time
import uuid


LEASE = "198.51.100.42"
GATEWAY = "192.0.2.1"
OTHER_LOCAL = "203.0.113.33"
PEER = "198.51.100.1"
LAN = "br-lan"
CLIENT = "client0"


def command(*args, check=True):
    return subprocess.run([str(arg) for arg in args], check=check,
                          capture_output=True, text=True)


def arp(source, target):
    """Return whether we received an ARP reply for our specific request."""
    mac = bytes.fromhex(Path("/sys/class/net", CLIENT, "address").read_text().strip().replace(":", ""))
    sender, recipient = map(socket.inet_aton, (source, target))
    header = struct.pack("!HHBBH", 1, 0x800, 6, 4, 1)
    frame = b"\xff" * 6 + mac + b"\x08\x06" + header + mac + sender + bytes(6) + recipient
    with socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x0806)) as raw:
        raw.bind((CLIENT, 0))
        raw.send(frame)
        deadline = time.monotonic() + 0.35
        while True:
            ready, _, _ = select.select([raw], [], [], max(deadline - time.monotonic(), 0))
            if not ready:
                return False
            reply = raw.recv(2048)
            if (len(reply) >= 42 and reply[:6] == mac and reply[20:22] == b"\x00\x02"
                    and reply[28:32] == recipient and reply[38:42] == sender):
                return True


def test():
    helper = Path(__file__).resolve().parents[1] / "packages/tenda-hg1-port-policy/files/hg1-half-bridge"
    # Run the installed functions directly with isolated interfaces and runtime storage.
    definitions = helper.read_text().split("\naction=")[0].replace(". /lib/functions/hg1-network.sh", "")
    prefix = "hb-" + uuid.uuid4().hex[:8]
    router, client, wan = (prefix + letter for letter in "rcw")
    created = []
    with tempfile.TemporaryDirectory() as temp:
        wrapper = Path(temp, "rpf.sh")
        wrapper.write_text(definitions + '\nrun=$1\n"$2" "$(ifindex "$lan")"\n')

        def ns(name, *args, check=True):
            return command("ip", "netns", "exec", name, *args, check=check)

        def ip(name, *args):
            return ns(name, "ip", *args).stdout.strip()

        def sysctl(iface, field, value=None):
            name = "net.ipv4.conf." + iface + "." + field
            if value is None:
                return ns(router, "sysctl", "-n", name).stdout.strip()
            ns(router, "sysctl", "-qw", name + "=" + str(value))

        def rpf(action):
            ns(router, "sh", wrapper, temp, action + "_lan_rpf")

        def reply(source, target):
            result = ns(client, sys.executable, __file__, "arp", source, target, check=False)
            if result.returncode not in (0, 2):
                raise RuntimeError(result.stderr)
            return result.returncode == 0

        def ping(target):
            return ns(client, "ping", "-n", "-I", LEASE, "-c", "1", "-W", "1",
                      target, check=False).returncode == 0

        try:
            for name in (router, client, wan):
                command("ip", "netns", "add", name)
                created.append(name)
                ip(name, "link", "set", "lo", "up")
            ip(router, "link", "add", LAN, "type", "veth", "peer", "name", CLIENT, "netns", client)
            ip(router, "link", "add", "pppoe-wan", "type", "veth", "peer", "name", "up0", "netns", wan)
            for name, dev in ((router, LAN), (client, CLIENT), (router, "pppoe-wan"), (wan, "up0")):
                ip(name, "link", "set", dev, "up")
            ip(router, "addr", "add", GATEWAY + "/24", "dev", LAN)
            ip(router, "addr", "add", LEASE, "peer", PEER, "dev", "pppoe-wan")
            ip(router, "addr", "add", OTHER_LOCAL + "/32", "dev", "lo")
            ip(wan, "addr", "add", PEER + "/32", "dev", "up0")
            ip(wan, "route", "add", LEASE + "/32", "dev", "up0")
            # A PPP link has no ARP. Provide only its two endpoints on the surrogate Ethernet link.
            for name, dev, remote, otherns, otherdev in (
                (wan, "up0", LEASE, router, "pppoe-wan"), (router, "pppoe-wan", PEER, wan, "up0")
            ):
                mac = ns(otherns, "cat", "/sys/class/net/" + otherdev + "/address").stdout.strip()
                ip(name, "neigh", "add", remote, "lladdr", mac, "nud", "permanent", "dev", dev)
            ns(router, "sysctl", "-qw", "net.ipv4.ip_forward=1")
            for iface in ("all", LAN):
                for field, value in (("arp_ignore", 1), ("arp_filter", 0), ("accept_local", 0), ("rp_filter", 0)):
                    sysctl(iface, field, value)

            assert not reply("0.0.0.0", LEASE) and reply("0.0.0.0", GATEWAY)
            mac = ns(client, "cat", "/sys/class/net/" + CLIENT + "/address").stdout.strip()
            ip(router, "neigh", "add", LEASE, "lladdr", mac, "nud", "permanent", "dev", LAN)
            ip(router, "route", "add", LEASE + "/32", "dev", LAN, "scope", "link", "proto", "66")
            ip(router, "route", "del", "table", "local", "local", LEASE + "/32", "dev", "pppoe-wan", "proto", "kernel")
            # Load the two actual forwarding rules emitted by the package. The
            # final counter records packets which failed those admission rules.
            fw = helper.read_text().split('cat > "$run/forward.new" <<EOF\n', 1)[1].split("\nEOF", 1)[0]
            for var, value in (("li", ns(router, "cat", "/sys/class/net/" + LAN + "/ifindex").stdout.strip()),
                               ("wi", ns(router, "cat", "/sys/class/net/pppoe-wan/ifindex").stdout.strip()),
                               ("owner", mac), ("ip", LEASE)):
                fw = fw.replace("$" + var, value)
            nftfile = Path(temp, "filter.nft")
            nftfile.write_text("table inet fixture {\nchain forward {\n"
                               "type filter hook forward priority 0; policy drop;\n"
                               + fw + "\ncounter drop\n}\n}\n")
            ns(router, "nft", "-f", nftfile)

            def forwarding_counts():
                listing = json.loads(ns(router, "nft", "-j", "list", "chain", "inet",
                                        "fixture", "forward").stdout)["nftables"]
                return [expr["counter"]["packets"] for entry in listing if "rule" in entry
                        for expr in entry["rule"]["expr"] if "counter" in expr]

            ip(client, "addr", "add", LEASE + "/32", "dev", CLIENT)
            ip(client, "route", "add", GATEWAY + "/32", "dev", CLIENT)
            ip(client, "route", "add", "default", "via", GATEWAY)
            assert not ip(client, "neigh", "show", "dev", CLIENT)
            assert not reply(LEASE, GATEWAY) and not ping(GATEWAY)
            print("Cold control: no gateway ARP reply or ICMP response")
            ip(client, "neigh", "flush", "dev", CLIENT)
            assert not ip(client, "neigh", "show", "dev", CLIENT)
            failure = ns(router, "sh", wrapper, Path(temp, "absent"), "enable_lan_rpf", check=False)
            assert failure.returncode != 0 and sysctl(LAN, "rp_filter") == "0"
            rpf("enable")
            assert sysctl(LAN, "rp_filter") == "2" and sysctl("all", "rp_filter") == "0"
            assert not reply("0.0.0.0", LEASE) and reply("0.0.0.0", GATEWAY)
            assert reply(LEASE, GATEWAY) and not reply(OTHER_LOCAL, GATEWAY)
            asymmetric = "198.18.0.9"
            ip(router, "route", "add", asymmetric + "/32", "dev", "pppoe-wan")
            assert reply(asymmetric, GATEWAY)
            assert ping(GATEWAY) and ping(PEER)
            authorized = forwarding_counts()
            assert authorized[0] and authorized[1] and not authorized[2]
            ns(client, "ip", "link", "set", CLIENT, "address", "02:11:22:33:44:55")
            assert not ping(PEER)
            rejected = forwarding_counts()
            assert rejected[:2] == authorized[:2] and rejected[2] > authorized[2]
            ns(client, "ip", "link", "set", CLIENT, "address", mac)
            assert ping(PEER)
            print("Active: gateway discovery, ACD, two-way forwarding and wrong-MAC drop counters passed")

            rpf("enable")
            rpf("restore")
            assert sysctl(LAN, "rp_filter") == "0"
            assert not reply(LEASE, GATEWAY)
            for inherited, local in ((1, 0), (2, 0), (0, 1), (0, 2)):
                sysctl("all", "rp_filter", inherited)
                sysctl(LAN, "rp_filter", local)
                rpf("enable")
                assert not Path(temp, "rpf-ifindex").exists()
                assert sysctl(LAN, "rp_filter") == str(local) and reply(LEASE, GATEWAY)
                rpf("restore")
                assert sysctl(LAN, "rp_filter") == str(local)
            # A marked policy must still select its own table throughout the handoff.
            ip(router, "route", "add", "unreachable", PEER + "/32", "table", "190")
            ip(router, "rule", "add", "fwmark", "19", "lookup", "190", "priority", "119")
            rules = ip(router, "rule", "show")
            def marked_denied():
                return ns(router, "ip", "route", "get", PEER, "from", LEASE, "iif", LAN,
                          "mark", "19", check=False).returncode == 2
            sysctl(LAN, "rp_filter", 0)
            assert marked_denied()
            rpf("enable")
            assert marked_denied() and ping(PEER) and ip(router, "rule", "show") == rules
            sysctl(LAN, "rp_filter", 1)
            rpf("restore")
            assert sysctl(LAN, "rp_filter") == "1" and marked_denied()
            sysctl(LAN, "rp_filter", 0)
            rpf("enable")
            ip(router, "link", "del", LAN)
            ip(router, "link", "add", LAN, "type", "dummy")
            sysctl(LAN, "rp_filter", 2)
            rpf("restore")
            assert sysctl(LAN, "rp_filter") == "2" and not Path(temp, "rpf-ifindex").exists()
            print("Lifecycle: repeated enable, restoration, existing policies, admin changes and replaced LAN passed")
        finally:
            for name in reversed(created):
                command("ip", "netns", "del", name, check=False)


if __name__ == "__main__":
    if sys.argv[1:2] == ["arp"]:
        sys.exit(0 if arp(*sys.argv[2:]) else 2)
    if os.geteuid() != 0:
        sys.exit("Run in a Linux environment with permission to create network namespaces.")
    test()
