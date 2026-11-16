#!/usr/bin/env python3
"""Run production BOSA I2C transfers under timed failure injection."""
from pathlib import Path
import os
import re
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ETH = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
SOURCE = Path(os.environ.get('HG1_I2C_DRIVER_DIR', str(ETH)))


class I2cTransactions(unittest.TestCase):
    def test_production_functions(self):
        source = (SOURCE / 'luna_gpon.c').read_text()
        include = SOURCE / 'luna_i2c.inc'
        if include.exists():
            self.assertIn('#include "luna_i2c.inc"', source)
            source += '\n' + include.read_text()
        names = ['i2c_wait_done', 'bosa_i2c_read8', 'bosa_i2c_write_raw', 'i2c_rd_bus']
        if 'static int i2c_wait_idle(' in source:
            names.insert(0, 'i2c_wait_idle')
        functions = []
        for name in names:
            start = source.index('static int ' + name + '(')
            end = source.index('\n}\n', start) + 3
            functions.append(source[start:end])
        settle = re.search(r'^#define I2C_XACT_SETTLE_US\s+[^\n]+', source, re.M)
        self.assertIsNotNone(settle)
        registers = (SOURCE / 'luna_gpon_regs.h').read_text()
        start = registers.index('#define I2C_CONFIG0')
        end = registers.index('\n', registers.index('#define I2C_BUSY_POLL_MAX', start))
        with tempfile.TemporaryDirectory(prefix='hg1-i2c-') as name:
            tmp = Path(name)
            (tmp / 'i2c_registers.inc').write_text(registers[start:end])
            (tmp / 'i2c_driver.inc').write_text(settle.group() + '\n' + '\n'.join(functions))
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                     '-Wno-unused-parameter', '-ffunction-sections', '-fdata-sections',
                     '-Wl,--gc-sections', '-I' + str(tmp)]
            if os.environ.get('HG1_I2C_PENDING_FIRST') == '1':
                flags.append('-DHG1_I2C_PENDING_FIRST')
            c = str(ROOT / 'tools/tenda-hg1/i2c_transaction_test.c')
            native = tmp / 'native'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            *flags, c, '-o', str(native)], check=True)
            def no_core():
                resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            subprocess.run([str(native)], check=True, timeout=60, preexec_fn=no_core)
            compiler = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            target = tmp / 'mips'
            subprocess.run([str(compiler), '-static', '-nostdlib', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-fno-pic',
                            '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            '-Wl,--section-start=.bss=0x500000', '-msoft-float',
                            '-mips32', '-mfix-rlx', '-mno-branch-likely',
                            '-fno-schedule-insns2', *flags, c,
                            str(ROOT / 'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(target)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(target)], check=True,
                           timeout=60, preexec_fn=no_core)


if __name__ == '__main__':
    unittest.main()
