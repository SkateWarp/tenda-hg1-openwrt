#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check local V26 watchdog/reset evidence and decode a supplied control word.

Only regular files are read. This tool never opens a serial port, /dev/mem,
network connection, or target MMIO, and never executes the stock instructions.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CONTROL_MASK = 0xE7CF8003
MAX_FILE_SIZE = 16 * 1024 * 1024


def read_regular(path):
    expected = os.lstat(path)
    if not stat.S_ISREG(expected.st_mode) or expected.st_size > MAX_FILE_SIZE:
        raise ValueError("expected a bounded regular file: " + str(path))
    flags = os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK
    fd = os.open(path, flags)
    with os.fdopen(fd, "rb") as stream:
        before = os.fstat(stream.fileno())
        if (not stat.S_ISREG(before.st_mode) or before.st_size > MAX_FILE_SIZE or
                (expected.st_dev, expected.st_ino) != (before.st_dev, before.st_ino)):
            raise ValueError("expected a bounded regular file: " + str(path))
        data = stream.read(MAX_FILE_SIZE + 1)
        after = os.fstat(stream.fileno())
        if len(data) != before.st_size or (
                before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (
                after.st_size, after.st_mtime_ns, after.st_ctime_ns):
            raise ValueError("file changed while reading: " + str(path))
        return data


def fingerprint(data, expected, label):
    if (len(data) != expected["size"] or
            hashlib.sha256(data).hexdigest() != expected["sha256"]):
        raise ValueError(label + " fingerprint differs")


def decode_control(value):
    if type(value) is not int or not 0 <= value <= 0xFFFFFFFF:
        raise ValueError("control word must be an unsigned 32-bit integer")
    return {
        "word": f"0x{value:08x}",
        "enable": value >> 31,
        "clock_scale": (value >> 29) & 3,
        "phase1_threshold": (value >> 22) & 31,
        "phase2_threshold": (value >> 15) & 31,
        "reset_mode": value & 3,
        "unclassified_bits": f"0x{value & ~CONTROL_MASK:08x}",
    }


def decode_log(data):
    names = {"WDT_E": "enable", "LX(MHz)": "lx_mhz",
             "WDT_CLK_SC": "clock_scale", "PH1_TO": "phase1_threshold",
             "PH2_TO": "phase2_threshold", "WDT_RESET_MODE": "reset_mode"}
    text = data.decode("utf-8", errors="strict")
    fields = {}
    for label, key in names.items():
        matches = re.findall(r"^" + re.escape(label) + r"=(\d+)(?:,.*)?$",
                             text, flags=re.MULTILINE)
        if len(matches) != 1:
            raise ValueError("expected one captured field: " + label)
        fields[key] = int(matches[0])
    return fields


def verify(lock, stock_path=None):
    stock = read_regular(stock_path or Path(lock["stock"]["path"]))
    fingerprint(stock, lock["stock"], "stock image")
    base = int(lock["stock"]["base_address"], 0)
    for span in lock["stock_spans"]:
        offset = int(span["address"], 0) - base
        if offset < 0 or offset + span["size"] > len(stock):
            raise ValueError("stock span outside image")
        fingerprint(stock[offset:offset + span["size"]], span, span["name"])

    def word(address):
        return struct.unpack_from(">I", stock, address - base)[0]

    def words(address, expected):
        actual = struct.unpack_from('>' + 'I' * len(expected), stock, address - base)
        if actual != tuple(expected):
            raise ValueError('restart instructions/data differ at ' + hex(address))

    # Exact CP0 interrupt mask, non-Apollo control selection, store ordering,
    # BTM write, one-millisecond delay argument, and final stock wait loop.
    words(0x8000683c, (0x40016000, 0x3421001f, 0x3821001f, 0x40816000))
    words(0x80006854, (0x3c028095, 0x8c434280, 0x24020371, 0x14620006, 0x3c02b800))
    words(0x8000687c, (0x3c038000, 0x34423268, 0x0c0019fb, 0xac430000,
                       0x08001a23, 0))
    words(0x800067ec, (0x3c02b800, 0x3c03f000, 0x34425220, 0x240403e8,
                       0xac430000, 0x08036450, 0))
    words(0x809228e8, (0, 0x96030002, 1, 0x8090caa0, 0x80921790,
                       0x809228d0, 0x5fa, 0xbf4, 0x2c))
    words(0x80922920, (0x96030002,))

    # Extract instruction immediates only after pinning the complete image.
    reset_word = (word(0x8000687C) & 0xFFFF) << 16
    reset_address = ((word(0x80006864) & 0xFFFF) << 16 |
                     (word(0x80006880) & 0xFFFF))
    btm_address = ((word(0x800067EC) & 0xFFFF) << 16 |
                   (word(0x800067F4) & 0xFFFF))
    btm_word = (word(0x800067F0) & 0xFFFF) << 16
    source_root = ROOT / lock["vendor_archive"]["extracted_root"]
    for source in lock["source_files"]:
        fingerprint(read_regular(source_root / source["path"]), source,
                    source["path"])
    chip_header = read_regular(source_root /
        'drivers/net/ethernet/realtek/rtl86900/sdk/include/hal/chipdef/chip.h')
    for name, value in ((b'APOLLO_CHIP_ID', b'03710000'),
                        (b'RTL9602C_CHIP_ID', b'96030002')):
        if not re.search(rb'#define\s+' + name + rb'\s+\(0x' + value + rb'\)', chip_header):
            raise ValueError('related BSP chip family definition differs')
    log = lock["captured_log"]
    log_data = read_regular(Path(log["path"]))
    fingerprint(log_data, log, "captured log")
    captured = decode_log(log_data)
    if captured != log["watchdog_fields"]:
        raise ValueError("captured watchdog fields differ")

    return {
        "stock_sha256": lock["stock"]["sha256"],
        "verified_stock_spans": len(lock["stock_spans"]),
        "verified_source_files": len(lock["source_files"]),
        "stock_restart_non_0371": {
            "control_address": f"0x{reset_address:08x}",
            "control": decode_control(reset_word),
            "following_btm_address": f"0x{btm_address:08x}",
            "following_btm_word": f"0x{btm_word:08x}",
            "delay_argument": word(0x800067F8) & 0xFFFF,
        },
        "vendor_rtl9602c_restart_control": decode_control(0x800F8000),
        "captured_watchdog_fields": captured,
        "archived_hal_chip_id": "0x96030002",
        "restart_sequence_verified": True,
        "limitations": [
            "No hardware access or reset qualification.",
            "Control fields are decoded, not converted to a measured timeout.",
            "Captured log has no SOC_ID or PHY bus/address mapping.",
        ],
    }


def verify_dtb(blob):
    """Check the built-in board's restart provider, without touching registers."""
    with tempfile.TemporaryDirectory(prefix='rtl9602c-reboot-dtb-') as directory:
        path = Path(directory) / 'board.dtb'
        path.write_bytes(blob)
        node = '/reboot@18003268'

        def get(args):
            result = subprocess.run(['fdtget', *args], capture_output=True, text=True)
            if result.returncode:
                raise ValueError('missing or malformed restart DTB property')
            return result.stdout.strip()

        for prop in ('#address-cells', '#size-cells'):
            if get(['-t', 'x', str(path), '/', prop]) != '1':
                raise ValueError('unsupported restart address geometry')
        if get(['-t', 's', str(path), '/', 'compatible']) != 'tenda,hg1-rtl9602c realtek,rtl9602c':
            raise ValueError('unsupported restart board')
        if set(get(['-p', str(path), node]).splitlines()) != {'compatible', 'reg'}:
            raise ValueError('unexpected restart properties')
        if get(['-l', str(path), node]):
            raise ValueError('unexpected restart children')
        if get(['-t', 's', str(path), node, 'compatible']) != 'realtek,rtl9602c-reboot':
            raise ValueError('restart compatible differs')
        if get(['-t', 'x', str(path), node, 'reg']) != '18003268 4 18005220 4':
            raise ValueError('restart registers differ')
    return {'bytes': len(blob), 'sha256': hashlib.sha256(blob).hexdigest(),
            'watchdog_control': '0x18003268', 'pcie_btm': '0x18005220',
            'scope': 'Full-chip restart request; physical reset remains unqualified'}


def uint32(text):
    try:
        value = int(text, 0)
        decode_control(value)
    except ValueError as error:
        raise argparse.ArgumentTypeError(str(error)) from error
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lock", type=Path,
                        default=ROOT / "config/watchdog-reset-evidence-lock.json")
    parser.add_argument("--stock", type=Path,
                        help="regular-file copy of the same pinned stock image")
    parser.add_argument("--control", type=uint32,
                        help="decode a literal captured 32-bit control word")
    parser.add_argument('--dtb', type=Path, help='audit a compiled HG1 board DTB')
    args = parser.parse_args()
    result = verify(json.loads(read_regular(args.lock)), args.stock)
    if args.control is not None:
        result["supplied_control"] = decode_control(args.control)
    if args.dtb:
        result['candidate_dtb'] = verify_dtb(read_regular(args.dtb))
    print(json.dumps(result, sort_keys=True, indent=2))


if __name__ == "__main__":
    main()
