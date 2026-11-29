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
    ap.add_argument("--reset-only", action="store_true", help="Exercise the periodic SerDes reset independently")
    ap.add_argument("--require-first-cause", action="store_true")
    ap.add_argument("--require-reset-gate", action="store_true",
                    help="Require confirmation of the emergency gate after MAC reset")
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
            if "luna_admin_drain_watch" in (rtl / "luna_loss_gate.h").read_text():
                before = "#define HAS_ADMIN_DRAIN_WATCH 1\n" + before
            if "struct luna_gate_failure" in (rtl / "luna_loss_gate.h").read_text():
                before = "#define HAS_GATE_DIAGNOSTICS 1\n" + before
            if "luna_loss_drop_queued()" in source:
                before = "#define HAS_FIFO_GATE 1\n" + before
                parts.extend(["gpon_fsm_handle", "luna_ds_ploam_drain"])
            if "luna_dis_applied(true)" in source:
                before = "#define HAS_DIS_GATE 1\n" + before
                parts[:0] = ["luna_dis_pin_locked", "luna_dis_release_pin", "luna_dis_tx_verified",
                             "luna_dis_applied"]
        else:
            before = definition(source, "gpon_wr_us_protected")
        reset_gate = 'hg1_close_upstream_for_reset("after", !ret)' in source
        if reset_gate:
            constructor = definition(source, "rtl9602c_gpon_construct")
            stages = (
                'luna_gpio_drive(laser_tx_dis, true, "TX_DISABLE inhibit")',
                'luna_pbuf_field(0, 0);',
                'hg1_close_upstream_for_reset("before", false)',
                'gpon_wait_rst_done()',
                'hg1_close_upstream_for_reset("after", !ret)',
                'luna_driver_ready = true;',
            )
            positions = [constructor.index(stage) for stage in stages]
            assert positions == sorted(positions)
            assert "luna_dis_applied(true)" not in constructor
            if "static bool luna_gtc_upstream_closed(void)" in source:
                parts.extend(("luna_gtc_upstream_closed", "luna_close_gtc_upstream"))
            parts.extend(("luna_upstream_closed", "luna_close_upstream",
                          "hg1_close_upstream_for_reset"))
        elif args.require_reset_gate:
            raise SystemExit("Confirmation of force-off must follow MAC reset completion")
        # r6 keeps this same tick operation inline. Lift its complete conditional
        # so the historical negative runs the original decision and counter.
        if "static void luna_unranged_reseat_poll(void)" in source:
            parts[:0] = ["luna_tx_reset_allowed", "luna_unranged_reseat_poll"]
        else:
            previous = re.search(r"^\tif \(unranged_reseat &&.*?\n\t\}", source, re.M | re.S)
            if not previous or "gpon_sds_synced++" not in previous.group():
                raise ValueError("The prepared tree has no known periodic reset hook")
            before += "\nstatic void luna_unranged_reseat_poll(void)\n{\n" + previous.group() + "\n}"
        (work / "driver-under-test.inc").write_text(
            before + "\n" + "\n".join(definition(source, name) for name in parts) + "\n")
        binary = str(work / "gate")
        options = ["-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                   "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-parameter",
                   "-I", tmp, "-I", str(rtl), str(HERE / "luna_loss_gate_test.c")]
        if args.require_first_cause:
            options.insert(0, "-DREQUIRE_GATE_DIAGNOSTICS")
        if reset_gate:
            options.insert(0, "-DHAS_RESET_GATE")
        if args.reset_only:
            options.insert(0, "-DRESET_ONLY")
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
