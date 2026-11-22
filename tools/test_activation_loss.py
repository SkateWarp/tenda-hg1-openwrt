#!/usr/bin/env python3
"""Exercise the production GPON state machine with downstream PLOAM and timed alarms."""
import argparse
import os
import shutil
import struct
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path, help="Prepared OpenWrt tree containing the GPON driver")
    parser.add_argument("--mips-cc", type=Path, help="Also run a static big-endian MIPS32 build in QEMU")
    parser.add_argument("--qemu", default="qemu-mips", help="MIPS user-mode emulator")
    parser.add_argument("--require-persistent-dis", action="store_true",
                        help="Require a cold restart to preserve an accepted serial disable")

    args = parser.parse_args()
    gpon = args.tree.resolve() / "target/linux/gpon-common/files-6.18/drivers/net/gpon"
    source = Path(__file__).with_name("activation_loss_test.c")
    with tempfile.TemporaryDirectory(prefix="gpon-loss-") as directory:
        work = Path(directory)
        (work / "linux").mkdir()
        (work / "linux/types.h").write_text(
            "#pragma once\n#include <stdint.h>\n#include <stdbool.h>\n#include <stddef.h>\n"
            "typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;\n"
            "typedef uint64_t u64; typedef int32_t s32;\n"
        )
        executable = work / "loss"
        flags = ["-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                 "-Wno-unused-parameter", "-I", str(work), "-I", str(gpon)]
        if 'gpon_ploam_dis_restore(' in (gpon / "gpon_ploam.h").read_text():
            flags.append("-DTEST_DIS_STORE")
        elif args.require_persistent_dis:
            flags.append("-DTEST_VOLATILE_DIS")
        sources = [str(source), str(gpon / "gpon_ploam.c"), str(gpon / "gpon_sn.c"),
                   str(gpon / "gpon_gem_us.c")]
        subprocess.run([os.environ.get("CC", "cc"), "-fsanitize=address,undefined", "-no-pie",
                        *flags, *sources, "-o", str(executable)], check=True)
        result = subprocess.run([executable], timeout=10)
        if result.returncode or not args.mips_cc:
            return result.returncode
        emulator = shutil.which(args.qemu)
        if not emulator:
            parser.error("MIPS emulator not found")
        # Target musl uses a Lexra TLS instruction unavailable on the emulated 4Kc.
        runtime = Path(__file__).resolve().parents[1] / "overlay/tools/tenda-hg1/mips_test_runtime.c"
        subprocess.run([str(args.mips_cc.resolve()), "-static", "-nostdlib", "-ffreestanding",
                        "-fno-builtin", "-fno-stack-protector", "-fno-pic", "-mno-abicalls",
                        "-G0", "-Wl,-e,_start", "-Wl,--section-start=.bss=0x500000",
                        "-msoft-float", "-mips32", "-mfix-rlx", "-mno-branch-likely",
                        "-fno-schedule-insns2", "-ffunction-sections", "-fdata-sections",
                        "-Wl,--gc-sections", *flags, *sources, str(runtime), "-lgcc",
                        "-o", str(executable)], check=True)
        with executable.open("rb") as binary:
            header = binary.read(52)
        if (header[:6] != bytes.fromhex("7f454c460102") or struct.unpack_from(">H", header, 18)[0] != 8
                or struct.unpack_from(">I", header, 36)[0] >> 28 != 5):
            raise ValueError(f"Unexpected MIPS ELF header {header[:6].hex()}; machine={header[18:20].hex()}, flags={header[36:40].hex()}")
        print("Verified ELF32 big-endian MIPS32. Running on the QEMU 4Kc.", flush=True)
        return subprocess.run([emulator, "-cpu", "4Kc", str(executable)], timeout=10).returncode


if __name__ == "__main__":
    raise SystemExit(main())
