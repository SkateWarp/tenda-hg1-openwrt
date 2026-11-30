#!/usr/bin/env python3
"""Create an isolated read-only HG1 RAM diagnostic from the checked Ethernet seed."""
import argparse
import hashlib
import json
import lzma
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import tempfile
import zlib


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"Unexpected Ethernet seed at {old.strip()!r}")
    return source.replace(old, new)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ram-seed", type=Path, required=True)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    seed, sdk, out = (p.resolve() for p in (args.ram_seed, args.sdk, args.out))
    if os.geteuid() != 0 or os.environ.get("HG1_PRIVATE_MOUNT") != "1":
        parser.error("Run in a private mount namespace with HG1_PRIVATE_MOUNT=1")
    if not out.is_dir() or any(out.iterdir()):
        parser.error("The output directory must be empty")
    source_dir = seed / "linux"
    config = (source_dir / ".config").read_text()
    if "# CONFIG_MTD_LUNA_NOR_WRITE is not set" not in config or "CONFIG_GPON_FLOW_DIAG=y" not in config:
        parser.error("The RAM seed must enable diagnostics and protect NOR")

    chain = next((sdk / "staging_dir").glob("toolchain-mips_mips32_gcc-*_musl"))
    cross = str(chain / "bin/mips-openwrt-linux-musl-")
    host = sdk / "staging_dir/host/bin"
    env = dict(os.environ, STAGING_DIR=str(sdk / "staging_dir/target-mips_mips32_musl"),
               KBUILD_BUILD_USER="hg1-ram", KBUILD_BUILD_HOST="local",
               KBUILD_BUILD_TIMESTAMP="Tue Nov 17 00:00:00 UTC 2026",
               KBUILD_BUILD_VERSION="1", SOURCE_DATE_EPOCH="1794873600", KCONFIG_NOTIMESTAMP="1")

    def run(*args, **kwargs):
        return subprocess.run([str(x) for x in args], check=True, env=env, **kwargs)

    switch_setup = r'''
	if (of_property_read_bool(of_root, "openwrt,hg1-half-asic-test")) {
		u32 ports = BIT(1) | BIT(ep->swm->cpu_port);
		int vid;

		/* Both test VLANs terminate on the copper test port and CPU. */
		for (vid = 3901; vid <= 3902; vid++) {
			rc = rtl9602c_vlan_write(ep, vid, ports, 0, 7);
			if (rc)
				return rc;
		}
		rc = hg1_sw_update(ep, SW_VLAN_EGRESS_TAG + 4, 3, 0);
		if (rc)
			return rc;
		/* The input and output virtual MAC are on the same test port. */
		rc = hg1_sw_update(ep, 0x1c088, BIT(1), BIT(1));
		if (rc)
			return rc;
	}
'''
    work = Path(tempfile.mkdtemp(prefix="kbuild-", dir=out))
    for n in ("upper", "overlay-work", "linux"):
        (work / n).mkdir()
    linux = work / "linux"
    run("mount", "-t", "overlay", "overlay", "-o",
        f"lowerdir={source_dir},upperdir={work/'upper'},workdir={work/'overlay-work'}", linux)
    try:
        rel = Path("drivers/net/ethernet/realtek")
        driver = linux / rel
        (driver / "half_bridge_lab.inc").write_bytes(Path(__file__).with_name("half_bridge_lab.inc").read_bytes())
        p = driver / "rtl9602c_eth.c"
        marker = "\trtl9602c_pon_notify(luna_gpon_vlan_filter_ok, pon_vid != 0);"
        p.write_text(replace_once(p.read_text(), marker, switch_setup + marker))
        p = driver / "rtl9602c_l34.c"
        code = replace_once(p.read_text(), "static ssize_t l34_proc_write(",
                            '#include "half_bridge_lab.inc"\n\nstatic ssize_t l34_proc_write(')
        code = replace_once(code, "if (buf[0] == 'w') {", "if (buf[0] == 'z') {\n\t\tret = half_lab_test(l, buf);\n\t} else if (buf[0] == 'w') {")
        code = replace_once(code, 'seq_printf(sf, "provisioned %u', 'half_lab_show(sf);\n\tseq_printf(sf, "provisioned %u')
        code = replace_once(code, "v |=  (0x2u << L34_SWTCR0_LIMDBC_SH);",
                            'if (!of_property_read_bool(of_root, "openwrt,hg1-half-asic-test"))\n\t\tv |= (0x2u << L34_SWTCR0_LIMDBC_SH);')
        if "#include <linux/of.h>" not in code.split("l34_init")[0]:
            pos = code.index("#include")
            code = code[:pos] + "#include <linux/of.h>\n" + code[pos:]
        p.write_text(code)
        rule = shlex.split((source_dir / rel / ".rtl9602c_eth.o.cmd").read_text().splitlines()[0])
        flags = [a for a in rule if a == "-fno-caller-saves" or a.startswith("-fmacro-prefix-map=")]
        assert len(flags) == 2
        run("make", "-s", "-C", linux, "-j12", "ARCH=mips", f"CROSS_COMPILE={cross}",
            "KCFLAGS=" + " ".join(flags), "vmlinux")
        elffile = linux / "vmlinux"
        syms = run(cross + "nm", "-n", elffile, stdout=subprocess.PIPE, text=True).stdout
        assert not re.search(r" [tT] luna_nor_(write|erase|panic_write)$", syms, re.M)
        assert b"half_asic setup" in elffile.read_bytes()

        dtb = out / "ram-readonly.dtb"
        shutil.copyfile(seed / "ram-readonly.dtb", dtb)
        run("fdtput", dtb, "/", "openwrt,hg1-half-asic-test")
        raw = out / "kernel.raw"
        compressed = out / "kernel.lzma"
        image = out / "hg1-half-asic-ram.uimg"
        run(cross + "objcopy", "-O", "binary", "-R", ".reginfo", "-R", ".notes",
            "-R", ".note", "-R", ".comment", "-R", ".mdebug", "-R", ".note.gnu.build-id", "-S", elffile, raw)
        with raw.open("ab") as stream:
            stream.write(dtb.read_bytes())
        end = int(re.search(r"^([0-9a-f]+) \w _end$", syms, re.M)[1], 16)
        assert 0x80000000 + raw.stat().st_size <= end < 0x81000000
        run(host / "lzma", "e", raw, "-lc1", "-lp2", "-pb2", compressed)
        run(host / "mkimage", "-A", "mips", "-O", "linux", "-T", "kernel", "-C", "lzma",
            "-a", "0x80000000", "-e", "0x80000000", "-n", "HG1 half bridge ASIC RAM", "-d", compressed, image)
        data = image.read_bytes()
        magic, header_crc, _, size, load, entry, payload_crc = struct.unpack(">7I", data[:28])
        assert magic == 0x27051956 and size == len(data) - 64 and load == entry == 0x80000000
        assert header_crc == zlib.crc32(data[:4] + bytes(4) + data[8:64])
        assert payload_crc == zlib.crc32(data[64:]) and 0x81000000 + len(data) < 0x81300000
        assert lzma.decompress(data[64:], format=lzma.FORMAT_ALONE) == raw.read_bytes()
        receipt = {"image_bytes": len(data), "image_sha256": hashlib.sha256(data).hexdigest(),
                   "image_crc32": f"{zlib.crc32(data):08x}", "config_sha256": hashlib.sha256(config.encode()).hexdigest(),
                   "read_only_nor": True, "ram_load": "0x81000000",
                   "scope": "Lab only. Fixed IPv4 UDP fixture over the physical copper port. Results require a physical HG1."}
        (out / "build.json").write_text(json.dumps(receipt, indent=2) + "\n")
        print(receipt, flush=True)
    finally:
        run("umount", linux)


if __name__ == "__main__":
    main()
