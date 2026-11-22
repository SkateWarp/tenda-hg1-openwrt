#!/usr/bin/env python3
"""Run the RTL9602C interrupt and state callbacks against an instrumented register bank."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

RTL = Path("target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek")
HERE = Path(__file__).resolve().parent

def definition(source, name):
    pattern = rf'^static [\w ]+ {name}\([^;]*?\)\n\{{.*?^\}}'
    match = re.search(pattern, source, re.M | re.S)
    if not match:
        raise ValueError(f"Function body missing: {name}")
    return match.group()

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("tree", type=Path, help="Prepared tree with luna_gpon.c and its driver headers")
    ap.add_argument("--mips-cc", type=Path, help="Compile for QEMU MIPS32 4Kc instead of the host")
    args = ap.parse_args()
    rtl = args.tree.resolve() / RTL
    source = (rtl / "luna_gpon.c").read_text()
    with tempfile.TemporaryDirectory(prefix="luna-loss-") as tmp:
        work = Path(tmp)
        parts = ["luna_op_us_ploam_flush", "luna_gpon_irq_handler", "gpon_fsm_set_state", "gpon_us_feed_rearm_light"]
        include = '#include "luna_loss_gate.h"'
        if include in source:
            if not (rtl / "luna_loss_gate.h").is_file():
                raise ValueError("The prepared tree lacks the included gate")
            before = '#define HAS_LOSS_GATE 1\n' + include
            if "luna_loss_drop_queued()" in source:
                before = "#define HAS_FIFO_GATE 1\n" + before
                parts.append("luna_ds_ploam_drain")
        else:
            before = definition(source, "gpon_wr_us_protected")
        (work / "driver-under-test.inc").write_text(
            before + "\n" + "\n".join(definition(source, name) for name in parts) + "\n")
        binary = str(work / "gate")
        options = ["-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                   "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-parameter",
                   "-I", tmp, "-I", str(rtl), str(HERE / "luna_loss_gate_test.c")]
        if args.mips_cc:
            rt = HERE.parent / "overlay/tools/tenda-hg1/mips_test_runtime.c"
            subprocess.run([str(args.mips_cc.resolve()), "-static", "-nostdlib", "-ffreestanding",
                            "-fno-builtin", "-fno-stack-protector", "-fno-pic", "-mno-abicalls",
                            "-G0", "-Wl,-e,_start", "-Wl,--section-start=.bss=0x500000",
                            "-msoft-float", "-mips32", "-mfix-rlx", "-mno-branch-likely",
                            "-fno-schedule-insns2", "-ffunction-sections", "-fdata-sections",
                            "-Wl,--gc-sections", *options, str(rt), "-lgcc", "-o", binary], check=True)
            command = ["qemu-mips", "-cpu", "4Kc", binary]
        else:
            subprocess.run([os.environ.get("CC", "cc"), "-fsanitize=address,undefined",
                            "-no-pie", *options, "-o", binary], check=True)
            command = [binary]
        return subprocess.run(command, cwd=work, timeout=15).returncode

if __name__ == "__main__":
    raise SystemExit(main())
