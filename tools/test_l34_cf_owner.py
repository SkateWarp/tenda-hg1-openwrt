#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build the WAN classifier regression using the encoder in a prepared OpenWrt tree."""
import argparse
import os
import re
import subprocess
import tempfile
from pathlib import Path

FILES = Path("target/linux/realtek-luna/files-6.18/drivers/net")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("openwrt", type=Path)
    args = parser.parse_args()
    sources = [p for p in (args.openwrt / "target/linux").rglob("rtl9602c_l34_logic.c")
               if (p.parent / "rtl9602c_l34_logic.h").is_file()]
    if len(sources) != 1:
        parser.error("expected one prepared flowcore encoder")
    source = sources[0].read_text()
    match = re.search(r"^void l34_cf_wan_encode\([^}]+^}", source, re.M)
    if not match:
        parser.error("could not locate the production classifier encoder")
    driver = args.openwrt / FILES / "ethernet/realtek"
    with tempfile.TemporaryDirectory() as tmp:
        temp = Path(tmp)
        encoder = temp / "encode.c"
        encoder.write_text("#include <stdint.h>\ntypedef uint32_t u32; typedef uint8_t u8;\n"
                           + match.group() + "\n")
        executable = temp / "test"
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                        "-Werror", "-O2", "-I", str(driver),
                        str(Path(__file__).with_suffix(".c")), str(encoder),
                        "-o", str(executable)], check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
