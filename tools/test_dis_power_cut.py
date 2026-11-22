#!/usr/bin/env python3
"""Kill QEMU after the journal confirms a disable and again after it confirms an enable."""
import argparse
import functools
import http.server
import os
from pathlib import Path
import shutil
import subprocess
import threading
from qemu_ethernet_base import VM, inputs, record, save

def run():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("tree", type=Path, help="Prepared OpenWrt tree")
    for name in ("kernel", "rootfs", "mips-cc", "output"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--barrier", choices=("production","filesystem","none"), default="production")
    args = p.parse_args()
    out, kernel, rootfs = (x.resolve() for x in (args.output,args.kernel,args.rootfs))
    cc = args.mips_cc.resolve()
    helper = args.tree.resolve()/"package/utils/gpon-emergency-state/src"
    fixture = Path(__file__).resolve().with_name("dis_power_test.c")
    out.mkdir(parents=True, exist_ok=False)
    os.chdir(out)
    fs, overlay, result = inputs(kernel, Path("guest"), rootfs, 1664*1024)
    served = out/"binaries"
    served.mkdir()
    binary = served/"journal-test"
    subprocess.run([str(cc),"-Os","-Werror","-Wall","-Wextra","-I",str(helper),str(fixture),"-o",str(binary)],check=True)
    digest = record(binary)["sha256"]
    result.update(barrier=args.barrier, boots=[], fixture=record(fixture), helper=record(helper/"gpon_dis_sync.c"),
                  test_program=record(binary), artifact_installed=False,
                  scope="MIPS Malta 4Kc with a private block2mtd-backed JFFS2. The host and backing disk stay powered. "
                        "The guest-only test sends synthetic commands through the production journal transaction.")
    server = http.server.ThreadingHTTPServer(("127.0.0.1",0),
        functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(served)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    net = ["-netdev","user,id=lan,restrict=on,net=192.168.1.0/24,guestfwd=tcp:192.168.1.4:80-cmd:nc "
           f"127.0.0.1 {server.server_port}","-device","virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile="]
    ready = ("grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && "
             "ip -4 addr show br-lan | grep -q 192.168.1.12")
    def transaction_boot(i, operations):
        vm = VM(kernel,fs,Path(f"boot-{i}"),overlay,network=net)
        try:
            vm.boot()
            vm.run(f"for i in $(seq 1 180); do {ready} && break; sleep 1; done; {ready}",timeout=240)
            if not operations:
                # Commit the first-boot OpenWrt network setup before any crash experiment.
                vm.reboot_to_exit()
                return
            vm.run("wget -T 30 http://192.168.1.4/journal-test -O /tmp/journal-test && "
                   f"echo '{digest}  /tmp/journal-test' | sha256sum -c - && chmod 700 /tmp/journal-test")
            for name in operations:
                try:
                    vm.run("/tmp/journal-test "+args.barrier+" "+name)
                except RuntimeError as error:
                    if args.barrier != "production" and name=="restored-disabled" and "UNEXPECTED CLEAR" in str(error):
                        result["unexpected_clear_after_ack"] = True
                        return
                    raise
            if i==3:
                vm.reboot_to_exit()
            else:
                vm.proc.kill()
                vm.proc.wait(timeout=10)
                shutil.copyfile(overlay, f"after-ack-{i}.bin")
            result["boots"].append({"index":i,"operations":operations,"end":"clean reboot" if i==3 else "SIGKILL"})
        finally:
            vm.close()
    try:
        for i, operations in enumerate(((),("init","disable"),("restored-disabled","enable"),("restored-clear",))):
            transaction_boot(i, operations)
            if result.get("unexpected_clear_after_ack"): break
        result["status"] = "EXPECTED_FAILURE" if result.get("unexpected_clear_after_ack") else "PASS"
    except BaseException as e:
        result.update(status="FAIL", error=str(e))
        raise
    finally:
        server.shutdown()
        server.server_close()
        save(out/"result.json",result)

if __name__=="__main__":
    run()
