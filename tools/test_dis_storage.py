#!/usr/bin/env python3
"""Exercise the RTL storage handoff and DIS journal on the host and in a MIPS guest."""
import argparse
import functools
import http.server
import os
from pathlib import Path
import subprocess
import tempfile
import tarfile
import threading

HERE = Path(__file__).resolve().parent
RTL = Path("target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek")

def run_guest(args, sources):
    from qemu_ethernet_base import VM, inputs, record, save

    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    binaries = out / "binaries"
    binaries.mkdir()
    for name, source in sources.items():
        compile_test(args.mips_cc.resolve(), source, name, binaries / name, ["-static"])
    archive = binaries / "tests.tar"
    with tarfile.open(archive, "w") as tar:
        for name in sources:
            tar.add(binaries / name, arcname=name)
    kernel = args.kernel.resolve()
    root, overlay, result = inputs(kernel, out / "guest", args.rootfs.resolve(), 1664 * 1024)
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(binaries))
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        network = ["-netdev", "user,id=lan,restrict=on,net=192.168.1.0/24,"
                   f"guestfwd=tcp:192.168.1.4:80-tcp:127.0.0.1:{server.server_port}",
                   "-device", "virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile="]
        previous = Path.cwd()
        os.chdir(out)
        vm = VM(kernel, root, Path("guest/boot"), overlay, network=network)
        try:
            vm.boot()
            ready = "grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && ip -4 addr show br-lan | grep -q 192.168.1.12"
            vm.run(f"for i in $(seq 180); do {ready} && break; sleep 1; done; {ready}", timeout=220)
            digest = record(archive)["sha256"]
            vm.run("wget -T 35 http://192.168.1.4/tests.tar -O /tmp/dis-tests.tar && "
                   f"echo '{digest}  /tmp/dis-tests.tar' | sha256sum -c - && "
                   "tar -xf /tmp/dis-tests.tar -C /tmp")
            print(vm.run("/tmp/dis_store_test"), flush=True)
            print(vm.run("mkdir -m 0700 /overlay/.dis-journal-test && "
                         "/tmp/dis_journal_test /overlay/.dis-journal-test --mounted-jffs2 && "
                         "rmdir /overlay/.dis-journal-test"), flush=True)
            vm.reboot_to_exit()
            result.update(status="PASS", binaries={name: record(binaries/name) for name in sources})
        except BaseException as error:
            result.update(status="FAIL", error=str(error))
            raise
        finally:
            vm.close()
            os.chdir(previous)
            server.shutdown()
            save(out / "result.json", result)

def compile_test(cc, source, name, binary, flags):
    subprocess.run([str(cc), "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-Wno-unused-function", "-I", str(source),
                    *flags, str(HERE / (name + ".c")), "-o", str(binary)], check=True)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    for opt in ["mips-cc", "kernel", "rootfs", "output"]:
        parser.add_argument("--" + opt, type=Path)
    args = parser.parse_args()
    guest = [args.mips_cc, args.kernel, args.rootfs, args.output]
    if any(guest) and not all(guest):
        parser.error("provide the target compiler, Malta kernel, HG1 SquashFS and a new output directory together")
    tree = args.tree.resolve()
    sources = {"dis_store_test": tree / RTL,
               "dis_journal_test": tree / "package/utils/gpon-emergency-state/src"}
    with tempfile.TemporaryDirectory(prefix="gpon-dis-") as temporary:
        work = Path(temporary)
        journal = work / "journal"
        journal.mkdir(mode=0o700)
        for name, source in sources.items():
            binary = work / name
            compile_test(os.getenv("CC", "cc"), source, name, binary,
                         ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"])
            arguments = [str(journal)] if name == "dis_journal_test" else []
            subprocess.run([str(binary), *arguments], cwd=work, check=True, timeout=60)
    if all(guest):
        run_guest(args, sources)

if __name__ == "__main__":
    main()
