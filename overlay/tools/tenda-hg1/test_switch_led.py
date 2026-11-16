#!/usr/bin/env python3
"""Run the production switch LED callbacks natively and on big-endian MIPS."""
import os
from pathlib import Path
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class SwitchLedTests(unittest.TestCase):
    def test_switch_led_ownership(self):
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        with tempfile.TemporaryDirectory(prefix='switch-led-') as temporary:
            p = Path(temporary)
            target = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
            sources = ['-I' + str(target), str(ROOT / 'tools/tenda-hg1/switch_led_test.c')]
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-sign-compare']
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined', *flags,
                            *sources, '-o', str(p / 'native')], check=True, timeout=30)
            subprocess.run([str(p / 'native')], check=True, timeout=15)
            cc = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            runtime = ROOT / 'tools/tenda-hg1/mips_test_runtime.c'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding', '-fno-builtin',
                            '-fno-pic', '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            '-Wl,--section-start=.bss=0x500000', '-msoft-float', '-mips32',
                            '-mfix-rlx', '-mno-branch-likely', '-fno-schedule-insns2',
                            *flags, *sources, str(runtime), '-lgcc', '-o', str(p / 'mips')],
                           env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')),
                           check=True, timeout=30)
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(p / 'mips')], check=True, timeout=15)


if __name__ == '__main__':
    unittest.main()
