#!/usr/bin/env python3
"""Run real flowcore C on the host and big-endian MIPS, without hardware MMIO."""
from pathlib import Path
import subprocess
import os
import resource
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
FLOW = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/flowcore'
ETH = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'

class DatapathTests(unittest.TestCase):
    def test_actual_driver_logic_on_two_architectures(self):
        with tempfile.TemporaryDirectory(prefix='hg1-datapath-') as temp:
            tmp = Path(temp)
            (tmp / 'linux').mkdir()
            (tmp / 'linux/types.h').write_text('''#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef uint64_t u64; typedef int32_t s32;
''')
            (tmp / 'linux/minmax.h').write_text('#define min(a,b) ((a)<(b)?(a):(b))\n')
            base = ['-std=gnu11', '-O1', '-g', '-ffunction-sections', '-fdata-sections',
                    '-I'+str(tmp), '-I'+str(FLOW), '-I'+str(ETH),
                    str(ROOT/'tools/tenda-hg1/datapath_test.c'),
                    str(FLOW/'rtl9602c_l34_logic.c'), '-Wl,--gc-sections']
            host = tmp / 'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined'] + base + ['-o',str(host)], check=True)
            subprocess.run([str(host)], check=True, timeout=30)
            cc = ROOT/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp / 'mips'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding', '-fno-builtin',
                            '-fno-stack-protector', '-fno-pic', '-mno-abicalls', '-G0',
                            '-Wl,-e,_start', str(ROOT/'tools/tenda-hg1/mips_test_runtime.c'),
                            '-msoft-float', '-mips32', '-mfix-rlx',
                            '-mno-branch-likely', '-fno-schedule-insns2'] + base + ['-o',str(mips)],
                           check=True, env=dict(os.environ, STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl')))
            trace = tmp/'qemu.log'
            def no_core(): resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            result = subprocess.run(['qemu-mips','-cpu','4Kc','-d','in_asm','-D',str(trace),str(mips)],
                                    timeout=30, preexec_fn=no_core)
            if result.returncode:
                print('QEMU failure, final executed instructions:')
                print('\n'.join(trace.read_text().splitlines()[-45:]))
                result.check_returncode()

if __name__ == '__main__':
    unittest.main()
