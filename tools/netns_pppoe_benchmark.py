#!/usr/bin/env python3
"""Run a LAN-to-WAN benchmark across isolated IPv4 NAT and kernel PPPoE."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time


def run(*args, **kwargs):
    completed = subprocess.run(args, text=True, capture_output=True, **kwargs)
    if completed.returncode:
        raise RuntimeError(f"{args!r} exited {completed.returncode}: {completed.stderr.strip()}")
    return completed.stdout


def namespace_id(pid):
    return os.readlink(f"/proc/{pid}/ns/net")


def wait_for(predicate, timeout=20):
    deadline = time.monotonic() + timeout
    while not predicate():
        if time.monotonic() >= deadline:
            raise TimeoutError("Timed out waiting for isolated test setup")
        time.sleep(.1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iperf", default="iperf3")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--duration", type=int, default=15)
    parser.add_argument("--omit", type=int, default=3)
    parser.add_argument("--repeat", type=int, default=3)
    parser.add_argument("--streams", nargs="+", type=int, default=[1, 4])
    parser.add_argument("--modes", nargs="+", choices=("upload", "download", "bidir"),
                        default=("upload", "download", "bidir"))
    parser.add_argument("--isolated", nargs=2, help=argparse.SUPPRESS)
    args = parser.parse_args()
    iperf = shutil.which(args.iperf)
    if not iperf or not os.path.isabs(iperf):
        parser.error("An executable iperf3 is required")
    if os.geteuid():
        parser.error("The private network namespace setup requires root")
    if not args.isolated:
        required = ("unshare", "nsenter", "mount", "ip", "tc", "nft", "pppoe-server",
                    "pppoe", "pppd", "sysctl", "ping", "ss", "sleep")
        missing = [name for name in required if not shutil.which(name)]
        if missing:
            parser.error(f"Missing commands: {', '.join(missing)}")
        os.execvp("unshare", ["unshare", "--mount", "--net", "--pid", "--fork",
                             "--kill-child=TERM", "--mount-proc", "--propagation", "private",
                             sys.executable, str(Path(__file__).resolve()), *sys.argv[1:],
                             "--isolated", namespace_id("self"), os.readlink("/proc/self/ns/mnt")])
    if (os.getpid() != 1 or namespace_id("self") == args.isolated[0] or
            os.readlink("/proc/self/ns/mnt") == args.isolated[1] or
            [link["ifname"] for link in json.loads(run("ip", "-j", "link", "show"))] != ["lo"]):
        raise RuntimeError("Refusing to configure anything outside a fresh private namespace")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    # pppd, pppoe-server and iproute2 keep machine-wide state under these mounts.
    run("mount", "-t", "tmpfs", "tmpfs", "/run")
    run("mount", "-t", "tmpfs", "tmpfs", "/etc/ppp")
    children, logs, nodes = [], [], {}

    def process(cmd, label):
        log = (out / (label + ".log")).open("w")
        logs.append(log)
        proc = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT)
        children.append(proc)
        return proc

    def cmd(node, *command):
        return ["nsenter", "-t", str(nodes[node].pid), "-n", "--", *command]

    def exec_at(node, *command, **kwargs):
        return run(*cmd(node, *command), **kwargs)

    def pair(left, dev1, right, dev2):
        run("ip", "link", "add", dev1, "type", "veth", "peer", "name", dev2)
        for node, dev in ((left, dev1), (right, dev2)):
            run("ip", "link", "set", dev, "netns", str(nodes[node].pid))
            exec_at(node, "ip", "link", "set", dev, "up")

    try:
        for node in ("client", "router", "ac", "server"):
            proc = process(["unshare", "--net", "sleep", "infinity"], node)
            wait_for(lambda: namespace_id(proc.pid) != namespace_id("self"))
            nodes[node] = proc
            exec_at(node, "ip", "link", "set", "lo", "up")
        pair("client", "lanclient", "router", "lan")
        pair("router", "access", "ac", "acnet")
        pair("ac", "servernet", "server", "wanserver")
        for node, dev in (("router", "access"), ("ac", "acnet")):
            vlan = dev + ".100"
            exec_at(node, "ip", "link", "add", "link", dev, "name", vlan, "type", "vlan", "id", "100")
            exec_at(node, "ip", "link", "set", vlan, "up")
        for node, dev, address in (("client", "lanclient", "192.0.2.2/24"),
                                   ("router", "lan", "192.0.2.1/24"),
                                   ("ac", "servernet", "203.0.113.1/24"),
                                   ("server", "wanserver", "203.0.113.2/24")):
            exec_at(node, "ip", "addr", "add", address, "dev", dev)
        exec_at("client", "ip", "route", "add", "default", "via", "192.0.2.1")
        exec_at("server", "ip", "route", "add", "default", "via", "203.0.113.1")
        for node in ("router", "ac"):
            exec_at(node, "sysctl", "-qw", "net.ipv4.ip_forward=1")
        opts = out / "ac.options"
        opts.write_text("noauth\nnoipv6\nnodeflate\nnobsdcomp\nnovj\n"
                        "mtu 1492\nmru 1492\nip-up-script /bin/true\nip-down-script /bin/true\n")
        process(cmd("ac", "pppoe-server", "-F", "-k", "-N", "1", "-I", "acnet.100",
                    "-L", "198.51.100.1", "-R", "198.51.100.2", "-O", str(opts),
                    "-q", shutil.which("pppd"), "-Q", shutil.which("pppoe")), "pppoe-server")
        process(cmd("router", "pppd", "nodetach", "logfd", "1", "plugin", "rp-pppoe.so",
                    "access.100", "noauth", "noipv6", "noipdefault", "defaultroute",
                    "nodeflate", "nobsdcomp", "novj", "mtu", "1492", "mru", "1492",
                    "ip-up-script", "/bin/true", "ip-down-script", "/bin/true"), "pppoe-client")
        wait_for(lambda: "198.51.100.2 peer 198.51.100.1" in
                 exec_at("router", "ip", "-4", "-o", "addr", "show"), 35)
        rules = """table ip benchmark {
          chain forward {
            type filter hook forward priority filter; policy drop;
            iifname "lan" oifname "ppp0" ip saddr 192.0.2.2 ip daddr 203.0.113.2 counter accept
            iifname "ppp0" oifname "lan" ct state established,related counter accept
          }
          chain postroute {
            type nat hook postrouting priority srcnat; policy accept;
            oifname "ppp0" ip saddr 192.0.2.2 counter masquerade
          }
        }
"""
        exec_at("router", "nft", "-f", "-", input=rules)
        exec_at("client", "ping", "-4", "-M", "do", "-c", "2", "-s", "1464",
                "-W", "3", "203.0.113.2")
        process(cmd("server", iperf, "-s", "-4", "-B", "203.0.113.2", "-J"), "iperf-server")
        wait_for(lambda: ":5201" in exec_at("server", "ss", "-ln4t"))

        def state():
            return {
                "forwarding_and_masquerade": json.loads(exec_at("router", "nft", "-j", "list", "table", "ip", "benchmark")),
                "router_links": json.loads(exec_at("router", "ip", "-j", "-s", "link", "show")),
                "router_qdiscs": json.loads(exec_at("router", "tc", "-j", "qdisc", "show")),
                "access_concentrator_links": json.loads(exec_at("ac", "ip", "-j", "link", "show")),
                "pppoe_channel": exec_at("router", "cat", "/proc/net/pppoe").strip(),
            }

        before = state()
        tool = Path(__file__).resolve().with_name("benchmark_routed_tcp.py")
        client = cmd("client", sys.executable, str(tool), "--iperf", iperf,
                     "--server", "203.0.113.2", "--bind", "192.0.2.2",
                     "--output", str(out / "traffic"), "--duration", str(args.duration),
                     "--omit", str(args.omit), "--repeat", str(args.repeat),
                     "--streams", *map(str, args.streams), "--modes", *args.modes)
        subprocess.run(client, check=True)
        after = state()
        (out / "path.json").write_text(json.dumps({"before": before, "after": after}, indent=2) + "\n")
        results = json.loads((out / "traffic/summary.json").read_text())
        for result in results["runs"]:
            if (result["client_bound_addresses"] != ["192.0.2.2"]
                    or result["server_observed_addresses"] != ["198.51.100.2"]):
                raise RuntimeError("The server did not see the router's translated PPP address")
        channel = before["pppoe_channel"]
        if not channel.endswith("access.100") or channel != after["pppoe_channel"]:
            raise RuntimeError("The router's PPPoE channel changed during the benchmark")
    finally:
        for proc in reversed(children):
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
        for log in logs:
            log.close()


if __name__ == "__main__":
    main()
