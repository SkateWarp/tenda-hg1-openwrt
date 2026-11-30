#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare destination-specific IPv4 forwarding MTUs on one synthetic WAN."""

import json
import os
import subprocess
import sys


def run(*argv, check=True):
    return subprocess.run(argv, capture_output=True, text=True, check=check,
                          env=dict(os.environ, LC_ALL="C"), timeout=12)


def attach(router_dev, peer_dev, ns, local, remote):
    run("ip", "netns", "add", ns)
    run("ip", "link", "add", router_dev, "type", "veth", "peer", "name", peer_dev)
    run("ip", "link", "set", peer_dev, "netns", ns)
    run("ip", "link", "set", router_dev, "up")
    run("ip", "addr", "add", local + "/24", "dev", router_dev)
    run("ip", "-n", ns, "link", "set", peer_dev, "up")
    run("ip", "-n", ns, "link", "set", "lo", "up")
    run("ip", "-n", ns, "addr", "add", remote + "/24", "dev", peer_dev)
    run("ip", "-n", ns, "route", "add", "default", "via", local)


def echo(destination, payload, expected_reply):
    result = run("ip", "netns", "exec", "client", "ping", "-n", "-M", "do",
                 "-c", "1", "-W", "1", "-s", str(payload), destination, check=False)
    output = result.stdout + result.stderr
    if expected_reply:
        assert result.returncode == 0 and "1 received" in output, output
    else:
        assert result.returncode and "192.0.2.1" in output, output
        assert "1280" in output and "Frag needed" in output, output
    return {"destination": destination, "ip_length": payload + 28, "reply": expected_reply,
            "fragmentation_needed_mtu": None if expected_reply else 1280}


def test_network():
    # /run/netns and each veth exist only in the disposable mount/network namespaces.
    # A new network namespace starts with loopback only. Read netlink directly
    # because a sysfs inherited from the host can show the parent namespace.
    interfaces = json.loads(run("ip", "-j", "link", "show").stdout)
    if [i["ifname"] for i in interfaces] != ["lo"]:
        raise RuntimeError("the router fixture requires a fresh network namespace")
    if os.readlink("/proc/self/ns/mnt") == os.readlink("/proc/1/ns/mnt"):
        raise RuntimeError("the router fixture requires a private mount namespace")
    run("mount", "-t", "tmpfs", "tmpfs", "/run")
    try:
        attach("lan0", "client0", "client", "192.0.2.1", "192.0.2.2")
        attach("wan0", "peer0", "peer", "198.51.100.1", "198.51.100.2")
        run("ip", "-n", "peer", "addr", "add", "198.51.100.3/32", "dev", "peer0")
        run("sysctl", "-q", "-w", "net.ipv4.ip_forward=1")
        run("ip", "route", "add", "198.51.100.2/32", "dev", "wan0", "mtu", "1280")
        paths = {}
        for address in ("198.51.100.2", "198.51.100.3"):
            route = json.loads(run("ip", "-j", "route", "get", address,
                                   "from", "192.0.2.2", "iif", "lan0").stdout)[0]
            assert route["dev"] == "wan0"
            paths[address] = route
        mtu = json.loads(run("ip", "-j", "link", "show", "dev", "wan0").stdout)[0]["mtu"]
        assert mtu == 1500
        packets = [echo("198.51.100.3", 1372, True), echo("198.51.100.2", 1372, False),
                   echo("198.51.100.2", 1252, True)]
        print(json.dumps({"wan_mtu": mtu, "routes": paths, "packets": packets,
                          "release": os.uname().release}, indent=2))
    finally:
        for ns in ("client", "peer"):
            run("ip", "netns", "delete", ns, check=False)


if __name__ == "__main__":
    if sys.argv[1:] == ["--router"]:
        test_network()
    else:
        subprocess.run(["unshare", "--net", "--mount", "--propagation", "private",
                        sys.executable, __file__, "--router"], check=True)
