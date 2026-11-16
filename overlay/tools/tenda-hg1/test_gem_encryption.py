#!/usr/bin/env python3
"""Exercise actual PLOAM and GEM cipher installation on host and big-endian MIPS."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ETH = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
GPON = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'


class GemEncryptionTests(unittest.TestCase):
    def test_wire_policy_register_failures_and_activation_lifetime(self):
        origin=Path(os.environ.get('HG1_GEM_SOURCE_TREE',ROOT))
        driver = (origin / ETH.relative_to(ROOT) / 'luna_gpon.c').read_text()
        self.assertRegex(driver, r'\.port_encrypt\s*=\s*luna_op_port_encrypt')
        self.assertEqual(driver.count('luna_ds_crypto_reset();'), 1)
        with tempfile.TemporaryDirectory(prefix='hg1-gem-crypto-') as name:
            tmp = Path(name)
            functions = []
            for signature in (
                'static int gpon_ds_cam_clean(unsigned int f)',
                'static void luna_op_port_encrypt(void *sh, u16 port, bool encrypted)',
                'static void luna_op_set_hw_onu_id(void *sh, u8 onu_id)',
                'bool luna_gpon_data_ready(void)',
                'bool luna_gpon_receive_ready(void)',
            ):
                start = driver.index(signature + '\n{')
                end = driver.index('\n}\n', start) + 3
                functions.append(driver[start:end])
            (tmp / 'driver_crypto.inc').write_text('\n'.join(functions))
            (tmp / 'linux').mkdir()
            (tmp / 'linux/types.h').write_text('''#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef uint64_t u64; typedef int32_t s32;
''')
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra',
                     '-Wno-unused-parameter', '-ffunction-sections',
                     '-fdata-sections', '-Wl,--gc-sections',
                     '-I' + str(tmp), '-I' + str(ETH), '-I' + str(GPON)]
            sources = [str(ROOT / 'tools/tenda-hg1/gem_encryption_test.c'),
                       str(GPON / 'gpon_ploam.c'), str(GPON / 'gpon_sn.c'),
                       str(GPON / 'gpon_gem_us.c')]
            host = tmp / 'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=all',
                            *flags, *sources, '-o', str(host)], check=True)
            subprocess.run([str(host)], check=True, timeout=45)
            cc = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp / 'mips'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-fno-pic',
                            '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            '-Wl,--section-start=.bss=0x500000',
                            '-msoft-float', '-mips32', '-mfix-rlx',
                            '-mno-branch-likely', '-fno-schedule-insns2',
                            *flags, *sources,
                            str(ROOT / 'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True, timeout=45)


if __name__ == '__main__':
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    unittest.main()
