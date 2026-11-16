#!/usr/bin/env python3
"""Verify the additive MIB UAPI using actual native and MIPS compiler headers."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
GPON = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'


class MibAbiTests(unittest.TestCase):
    def test_real_native_and_mips_layouts(self):
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        compilers = list((ROOT / 'staging_dir').glob(
            'toolchain-mips_mips32_gcc-*_musl/bin/mips-openwrt-linux-musl-gcc'))
        self.assertEqual(len(compilers), 1)
        with tempfile.TemporaryDirectory(prefix='mib-abi-') as name:
            output = Path(name)
            source = ROOT / 'tools/tenda-hg1/mib_abi_test.c'
            common = ['-std=gnu11', '-Wall', '-Wextra', '-Werror', '-I' + str(GPON), '-c', str(source)]
            for suffix, definitions in [('libc', []), ('kernel', ['-DHG1_KERNEL_UAPI'])]:
                subprocess.run(['cc', *definitions, *common, '-o', str(output / ('native-' + suffix + '.o'))], check=True)
                subprocess.run([str(compilers[0]), '-DHG1_MIPS_ABI', *definitions, '-mips32', '-msoft-float',
                                '-mfix-rlx', *common, '-o', str(output / ('mips-' + suffix + '.o'))], check=True,
                               env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')))
        print('PASS: real native/MIPS UAPI layouts, unchanged profile/query/check, table action 4, '
              '24-byte dump prefix, 792-byte dump and 4128-byte snapshot.')


if __name__ == '__main__':
    unittest.main()
