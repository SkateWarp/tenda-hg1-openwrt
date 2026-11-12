#!/usr/bin/env python3
"""Inspect unsigned HG1 payloads offline; never opens a device or writes flash."""
import argparse
import hashlib
import json
import lzma
from pathlib import Path
import struct
import zlib

KERNEL_LIMIT = 0x20a000
ROOTFS_PARTITION = 0x580000
RECORD_RESERVED = 0
ROOTFS_LIMIT = ROOTFS_PARTITION - RECORD_RESERVED
MAX_KERNEL_DECOMPRESSED = 32 * 1024 * 1024
LZMA_MEMORY_LIMIT = 32 * 1024 * 1024


def inspect(kernel, rootfs, expected_dtb=None):
    checks = {}
    k = kernel.read_bytes()
    r = rootfs.read_bytes()
    checks['kernel_fits_bank'] = len(k) <= KERNEL_LIMIT
    checks['rootfs_fits_single_slot'] = len(r) <= ROOTFS_LIMIT
    details = {}
    checks['uimage_header_present'] = len(k) >= 64
    if len(k) >= 64:
        magic, hcrc, stamp, size, load, entry, dcrc, osid, arch, kind, comp, name = struct.unpack('>7I4B32s', k[:64])
        header = bytearray(k[:64])
        header[4:8] = b'\0' * 4
        checks.update({
            'uimage_magic': magic == 0x27051956,
            'uimage_header_crc': zlib.crc32(header) & 0xffffffff == hcrc,
            'uimage_exact_payload_length': size == len(k) - 64,
            'uimage_payload_crc': zlib.crc32(k[64:]) & 0xffffffff == dcrc,
            'uimage_mips_linux_kernel_lzma': (osid, arch, kind, comp) == (5, 5, 2, 3),
            'uimage_stock_load_and_entry': load == entry == 0x80000000,
        })
        details['uimage'] = {'load': hex(load), 'entry': hex(entry), 'payload_bytes': size,
                             'compression_id': comp, 'name': name.rstrip(b'\0').decode('ascii', 'replace')}
        checks['lzma_stream_decodes_within_32mib'] = False
        checks['lzma_stream_complete_without_trailing_data'] = False
        if expected_dtb is not None:
            checks['kernel_ends_with_expected_dtb'] = False
        try:
            decoder = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE,
                                           memlimit=LZMA_MEMORY_LIMIT)
            decoded = decoder.decompress(k[64:], max_length=MAX_KERNEL_DECOMPRESSED + 1)
            bounded = 0 < len(decoded) <= MAX_KERNEL_DECOMPRESSED
            checks['lzma_stream_decodes_within_32mib'] = bounded
            checks['lzma_stream_complete_without_trailing_data'] = decoder.eof and not decoder.unused_data
            details['decompressed_kernel'] = {'bytes': len(decoded),
                                              'limit': MAX_KERNEL_DECOMPRESSED}
            if bounded and decoder.eof and not decoder.unused_data:
                details['decompressed_kernel']['sha256'] = hashlib.sha256(decoded).hexdigest()
                if expected_dtb is not None:
                    dtb = expected_dtb.read_bytes()
                    checks['kernel_ends_with_expected_dtb'] = (
                        len(dtb) >= 40 and dtb[:4] == b'\xd0\x0d\xfe\xed'
                        and len(decoded) > len(dtb) and decoded.endswith(dtb))
                    details['expected_dtb_sha256'] = hashlib.sha256(dtb).hexdigest()
        except lzma.LZMAError:
            details['lzma_error'] = 'invalid_stream_or_decoder_memory_limit'
    checks['squashfs_superblock_present'] = len(r) >= 96
    if len(r) >= 96:
        magic, = struct.unpack_from('<I', r)
        compression, = struct.unpack_from('<H', r, 20)
        major, minor = struct.unpack_from('<HH', r, 28)
        used, = struct.unpack_from('<Q', r, 40)
        checks['squashfs_magic_and_version'] = magic == 0x73717368 and (major, minor) == (4, 0)
        checks['squashfs_extent'] = 96 <= used <= len(r)
        details['squashfs'] = {'bytes_used': used, 'compression_id': compression, 'version': f'{major}.{minor}'}
    return {
        'status': 'PASS' if all(checks.values()) else 'FAIL',
        'scope': 'Offline bank fit, uImage CRC and bounded LZMA decoding, optional appended-DTB identity, and SquashFS superblock only; filesystem contents and hardware are checked separately.',
        'kernel': {'path': str(kernel.resolve()), 'bytes': len(k), 'limit': KERNEL_LIMIT,
                   'headroom': KERNEL_LIMIT-len(k), 'sha256': hashlib.sha256(k).hexdigest()},
        'rootfs': {'path': str(rootfs.resolve()), 'bytes': len(r), 'limit': ROOTFS_LIMIT,
                   'headroom': ROOTFS_LIMIT-len(r), 'sha256': hashlib.sha256(r).hexdigest()},
        'layout': 'hg1-stock-single-v1', 'signed_record_reserved_bytes': RECORD_RESERVED, 'checks': checks, **details,
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--kernel', type=Path, required=True)
    ap.add_argument('--rootfs', type=Path, required=True)
    ap.add_argument('--report', type=Path)
    ap.add_argument('--expected-dtb', type=Path)
    args = ap.parse_args()
    for path in (args.kernel, args.rootfs, *([args.expected_dtb] if args.expected_dtb else [])):
        if not path.is_file() or Path('/dev') in path.resolve().parents:
            ap.error(f'expected an ordinary payload file: {path}')
    report = inspect(args.kernel, args.rootfs, args.expected_dtb)
    text = json.dumps(report, indent=2) + '\n'
    if args.report:
        args.report.write_text(text)
    print(text, end='')
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(main())
