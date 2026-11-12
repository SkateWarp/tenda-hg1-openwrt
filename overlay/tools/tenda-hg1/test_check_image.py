import importlib.util
import lzma
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

spec = importlib.util.spec_from_file_location('check_image', Path(__file__).with_name('check_image.py'))
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)


def kernel(payload=b'kernel fixture' * 64, compressed=None):
    compressed = lzma.compress(payload, format=lzma.FORMAT_ALONE) if compressed is None else compressed
    fields = [0x27051956, 0, 0, len(compressed), 0x80000000, 0x80000000,
              zlib.crc32(compressed), 5, 5, 2, 3, b'HG1 test']
    fields[1] = zlib.crc32(struct.pack('>7I4B32s', *fields))
    return struct.pack('>7I4B32s', *fields) + compressed


def rootfs(size=128):
    data = bytearray(size)
    struct.pack_into('<I', data, 0, 0x73717368)
    struct.pack_into('<H', data, 20, 4)
    struct.pack_into('<HH', data, 28, 4, 0)
    struct.pack_into('<Q', data, 40, size)
    return bytes(data)


class Limits(unittest.TestCase):
    def inspect(self, k, r, dtb=None):
        with tempfile.TemporaryDirectory() as directory:
            kp, rp, dp = [Path(directory) / p for p in ('kernel', 'rootfs', 'board.dtb')]
            kp.write_bytes(k)
            rp.write_bytes(r)
            if dtb is not None:
                dp.write_bytes(dtb)
            return check.inspect(kp, rp, dp if dtb is not None else None)

    def test_exact_single_slot_limits(self):
        k = kernel()
        self.assertEqual(check.KERNEL_LIMIT, 0x20a000)
        with patch.object(check, 'KERNEL_LIMIT', len(k)):
            result = self.inspect(k, rootfs(check.ROOTFS_LIMIT))
        self.assertEqual(result['status'], 'PASS')
        self.assertEqual(result['kernel']['headroom'], 0)
        self.assertEqual(result['rootfs']['headroom'], 0)
        self.assertEqual(check.ROOTFS_PARTITION - check.ROOTFS_LIMIT, 0)

    def test_kernel_one_byte_over(self):
        k = kernel()
        with patch.object(check, 'KERNEL_LIMIT', len(k) - 1):
            result = self.inspect(k, rootfs())
        self.assertFalse(result['checks']['kernel_fits_bank'])
        self.assertEqual(result['status'], 'FAIL')

    def test_rootfs_cannot_exceed_flash_end(self):
        self.assertFalse(self.inspect(kernel(), rootfs(check.ROOTFS_LIMIT + 1))['checks']['rootfs_fits_single_slot'])

    def test_corrupt_payload_crc(self):
        data = bytearray(kernel())
        data[-1] ^= 1
        self.assertFalse(self.inspect(data, rootfs())['checks']['uimage_payload_crc'])

    def test_truncated_files(self):
        self.assertEqual(self.inspect(b'bad', b'bad')['status'], 'FAIL')

    def test_truncated_squashfs(self):
        self.assertFalse(self.inspect(kernel(), rootfs()[:-1])['checks']['squashfs_extent'])

    def test_header_crc_cannot_make_non_lzma_valid(self):
        result = self.inspect(kernel(compressed=b'not an LZMA kernel'), rootfs())
        self.assertTrue(result['checks']['uimage_payload_crc'])
        self.assertFalse(result['checks']['lzma_stream_decodes_within_32mib'])
        self.assertEqual(result['status'], 'FAIL')

    def test_decompressed_size_is_bounded(self):
        with patch.object(check, 'MAX_KERNEL_DECOMPRESSED', 1024):
            result = self.inspect(kernel(payload=b'x' * 1025), rootfs())
        self.assertFalse(result['checks']['lzma_stream_decodes_within_32mib'])
        self.assertEqual(result['status'], 'FAIL')

    def test_truncated_lzma_stream(self):
        stream = lzma.compress(b'kernel' * 200, format=lzma.FORMAT_ALONE)
        self.assertFalse(self.inspect(kernel(compressed=stream[:-3]), rootfs())['checks']['lzma_stream_complete_without_trailing_data'])

    def test_trailing_data_rejected(self):
        stream = lzma.compress(b'kernel', format=lzma.FORMAT_ALONE)
        self.assertFalse(self.inspect(kernel(compressed=stream + b'garbage'), rootfs())['checks']['lzma_stream_complete_without_trailing_data'])

    def test_expected_dtb_is_bound_to_kernel_payload(self):
        dtb = b'\xd0\x0d\xfe\xed' + bytes(60)
        good = self.inspect(kernel(payload=b'kernel' + dtb), rootfs(), dtb)
        bad = self.inspect(kernel(payload=b'kernel' + dtb), rootfs(), dtb[:-1] + b'x')
        self.assertTrue(good['checks']['kernel_ends_with_expected_dtb'])
        self.assertFalse(bad['checks']['kernel_ends_with_expected_dtb'])


if __name__ == '__main__':
    unittest.main()
