#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import argparse
import pathlib
import resource
import subprocess
import tempfile

parser = argparse.ArgumentParser(description="Exercise the prepared HG1 owner and actual OMCI readers")
parser.add_argument("tree", type=pathlib.Path)
parser.add_argument("--cc", default="cc")
parser.add_argument("--qemu")
parser.add_argument("--lease", action="store_true")
args = parser.parse_args()
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
core = args.tree / "target/linux/gpon-common/files-6.18/drivers/net/gpon"
eth = args.tree / "target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek"
helpers = {
    core / "gpon_omci_me.c": ["enum omci_dgem omci_dgem_classify(", "static const struct omci_me_inst *omci_store_get(",
                             "static bool omci_filter_ctp(", "static u16 omci_filter_vid(", "static bool omci_ctp_alloc("],
    eth / "luna_gpon.c": ["static u8 luna_svc_flow(", "static u8 luna_svc_qid(", "u8 luna_gpon_svc_flow("],
    eth / "luna_service_pool.inc": ["static int luna_alloc_slot(", "static bool luna_queue_geometry(",
                                   "static bool luna_svc_geometry_ok(", "static bool luna_data_queue_geometry_ok("],
}
if args.lease:
    glue = {eth / "luna_gpon.c": ["static int luna_data_offload_quiesce(bool wait)",
                                 "static int luna_data_offload_block(void)\n{", "static int hg1_wan_vlan_set("],
            eth / "luna_service_pool.inc": ["static unsigned int luna_svc_projection(",
                                            "static bool luna_lease_projection_matches(",
                                            "static void luna_svc_publish("]}
with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    (tmp / "linux").mkdir()
    (tmp / "linux/types.h").write_text('''#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
''')
    code = []
    for file, signatures in helpers.items():
        source = file.read_text()
        for signature in signatures:
            start = source.index(signature)
            code.append(source[start:source.index("\n}\n", start) + 3])
    (tmp / "readers.inc").write_text("\n".join(code))
    if args.lease:
        code = []
        for file, signatures in glue.items():
            source = file.read_text()
            for signature in signatures:
                start = source.index(signature)
                code.append(source[start:source.index("\n}\n", start) + 3])
        (tmp / "lease_glue.inc").write_text("\n".join(code))
    fixture = pathlib.Path(__file__).with_name("test_upstream_lease.c") if args.lease else pathlib.Path(__file__).with_suffix(".c")
    flags = []
    runtime = []
    if args.qemu:
        flags = ["-static", "-nostdlib", "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
                 "-fno-pic", "-mno-abicalls", "-G0", "-Wl,-e,_start", "-Wl,--section-start=.bss=0x500000",
                 "-mips32", "-msoft-float", "-mfix-rlx", "-mno-branch-likely", "-fno-schedule-insns2"]
        runtime = [str(args.tree / "tools/tenda-hg1/mips_test_runtime.c"), "-lgcc"]
    else:
        flags = ["-pthread", "-no-pie", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    binary = tmp / "test"
    subprocess.run([args.cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", *flags, "-I", str(tmp),
                    "-I", str(core), "-I", str(eth), str(fixture), *runtime, "-o", str(binary)], check=True)
    subprocess.run(([args.qemu, "-cpu", "4Kc"] if args.qemu else []) + [str(binary)], check=True)
