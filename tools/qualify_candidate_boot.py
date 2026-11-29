#!/usr/bin/env python3
"""Boot both HG1 userspace profiles and exercise their production factory reset on MIPS Malta."""
from argparse import ArgumentParser
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import hashlib
import json
import re
import shlex
import socket
import ssl
import sys
import tempfile
import time
import urllib.error
import urllib.request

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "overlay/tools/tenda-hg1"))
from qemu_control import VM, inputs
from qemu_jffs2 import ready


def require_version(vm, name, expected):
    vm.run(
        'test "$(apk query --installed --fields version --format json '
        + shlex.quote(name) + " | jsonfilter -e '@[0].version')\" = "
        + shlex.quote(expected)
    )


def luci_login(port):
    opener = urllib.request.build_opener(
        urllib.request.ProxyHandler({}),
        urllib.request.HTTPSHandler(context=ssl._create_unverified_context()),
    )
    address = f"https://127.0.0.1:{port}/cgi-bin/luci/"
    last_error = None
    for _ in range(24):
        try:
            try:
                response = opener.open(address, timeout=12)
            except urllib.error.HTTPError as error:
                response = error
            with response:
                page = response.read()
                if (response.status in (200, 403) and b"luci_username" in page
                        and b"luci_password" in page):
                    return {"status": response.status, "body_bytes": len(page)}
                last_error = f"HTTP {response.status}, {len(page)} bytes"
        except OSError as error:
            last_error = str(error)
        time.sleep(1)
    raise RuntimeError(f"Unreachable LuCI login form: {last_error}")


def package_list_hash(vm):
    output = vm.run("grep -E '^[PV]:' /lib/apk/db/installed | sha256sum")
    match = re.search(r"(?m)^([0-9a-f]{64})\s+-\s*$", output)
    if not match:
        raise RuntimeError("The guest returned no installed package list digest")
    return match[1]


def qualify(profile, candidate, kernel, extra_apk, composition):
    full = profile == "full"
    versions = composition["full_installed_packages" if full else "base_installed_packages"]
    expected_rootfs = composition["full_rootfs" if full else "minimal_rootfs"]
    scratch = Path(tempfile.mkdtemp(prefix="hg1-vm-"))
    root, overlay, report = inputs(kernel, scratch / "media", candidate / profile / "unsigned-rootfs.bin", 0x1a0000)
    if report["rootfs"] != expected_rootfs:
        raise ValueError(f"{profile} SquashFS does not match the composition manifest")
    report.update(profile=profile, checks=[])
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    network = [
        "-netdev", f"user,id=lan,restrict=on,net=192.168.1.0/24,hostfwd=tcp:127.0.0.1:{port}-192.168.1.12:443",
        "-device", "virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=",
    ]
    if not full:
        blob = extra_apk.read_bytes()
        disk = scratch / "addon.disk"
        disk.write_bytes(blob + b"\xff" * (-len(blob) % 4096))
        network.extend(["-drive", f"file={disk},if=none,format=raw,readonly=on,id=addon",
                        "-device", "virtio-blk-pci,drive=addon"])

    before_reset = None
    try:
        for cycle in (1, 2):
            vm = VM(kernel, root, scratch / f"boot{cycle}", overlay, network=network)
            try:
                ready(vm)
                lan_ready = ("pidof netifd >/dev/null && pidof rpcd >/dev/null && pidof uhttpd >/dev/null "
                             "&& ip -4 addr show br-lan | grep -qw 192.168.1.12")
                vm.run("for n in $(seq 1 90); do " + lan_ready + " && break; sleep 1; done; " + lan_ready,
                       timeout=110)
                count = len(versions) + int(not full and cycle == 2)
                vm.run(f'''test "$(grep -c '^P:' /lib/apk/db/installed)" = {count}''')
                require_version(vm, "tenda-hg1-port-policy", versions["tenda-hg1-port-policy"])
                if full:
                    require_version(vm, "kmod-hg1-gpon", versions["kmod-hg1-gpon"])
                    require_version(vm, "tenda-hg1-iptv", versions["tenda-hg1-iptv"])
                    module_digest = composition["module_elf_sha256"]
                    vm.run(f'''test "$(sha256sum /lib/modules/*/luna_gpon.ko | cut -d' ' -f1)" = {module_digest}''')
                    vm.run("test -L /etc/rc.d/S06luna-gpon && test -L /etc/rc.d/S99hg1-iptv "
                           "&& test -x /etc/init.d/hg1-iptv")
                else:
                    vm.run("! grep -qx 'P:kmod-hg1-gpon' /lib/apk/db/installed "
                           "&& ! grep -qx 'P:tenda-hg1-iptv' /lib/apk/db/installed "
                           "&& test ! -e /etc/rc.d/S06luna-gpon")
                login = luci_login(port)
                if cycle == 1:
                    if not full:
                        pkg = shlex.quote("/tmp/" + extra_apk.name)
                        digest = hashlib.sha256(blob).hexdigest()
                        vm.run(f'''head -c {len(blob)} /dev/vdc > {pkg} && test "$(sha256sum {pkg} | cut -d' ' -f1)" = {digest} && apk --network=no add {pkg}''')
                        require_version(vm, "pppoe-discovery", composition["full_installed_packages"]["pppoe-discovery"])
                    vm.run("uci set system.@system[0].hostname=candidate-reset-check && uci commit system")
                    if full:
                        vm.run("uci set hg1_services.voice.enabled=1 && uci commit hg1_services")
                    vm.run("/libexec/hg1-factory-reset -y && . /lib/functions/hg1-factory-reset.sh "
                           "&& hg1_reset_pending && sync")
                    report["reset_requested"] = True
                    before_reset = package_list_hash(vm)
                    observed_packages = before_reset
                else:
                    vm.run('test "$(uci get system.@system[0].hostname)" = OpenWrt '
                           "&& . /lib/functions/hg1-factory-reset.sh && ! hg1_reset_pending")
                    if full:
                        vm.run('test "$(uci get hg1_services.voice.enabled)" = 0')
                    else:
                        require_version(vm, "pppoe-discovery", composition["full_installed_packages"]["pppoe-discovery"])
                    observed_packages = package_list_hash(vm)
                    if observed_packages != before_reset:
                        raise RuntimeError("Installed packages or versions changed across reset")
                vm.reboot_to_exit()
                faults = (b"kernel panic", b"out of memory:", b"oom-kill:",
                          b"cpu 0 unable to handle", b"squashfs error:")
                if any(fault in vm.output.lower() for fault in faults):
                    raise RuntimeError("Guest console reported a kernel, memory or SquashFS fault")
                report["checks"].append({
                    "boot": cycle, "initial_package_count": count,
                    "version_list_sha256": observed_packages, "management_https": login,
                    "writable_jffs2": True, "service_checks": True, "panic_oom_squashfs_errors": False,
                })
            finally:
                vm.close()
        report["status"] = "PASS"
    except Exception as error:
        report.update(status="FAIL", error=str(error)[:1200])
        raise
    finally:
        evidence = json.dumps(report, indent=2) + "\n"
        (scratch / "result.json").write_text(evidence)
        print(f"{profile}: {report['status']} ({scratch})", flush=True)
    (candidate / "qualification" / f"qemu-{profile}.json").write_text(evidence)


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--malta-kernel", type=Path, required=True)
    parser.add_argument("--extra-apk", type=Path, required=True, help="Signed pppoe-discovery APK in the matching feed")
    parser.add_argument("--profile", choices=("full", "ethernet-base"), action="append")
    args = parser.parse_args()
    candidate = args.candidate.resolve()
    composition = json.loads((candidate / "qualification/composition.json").read_text())
    profiles = args.profile or ["full", "ethernet-base"]
    with ThreadPoolExecutor(max_workers=len(profiles)) as pool:
        jobs = [pool.submit(qualify, profile, candidate, args.malta_kernel.resolve(),
                            args.extra_apk.resolve(), composition) for profile in profiles]
        for job in jobs:
            job.result()


if __name__ == "__main__":
    main()
