#!/usr/bin/env python3
"""Run the production switch panel and optical trigger callbacks natively and on big-endian MIPS."""
import os
from pathlib import Path
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class PanelOwnerTests(unittest.TestCase):
    def test_legacy_hg1_rejected_before_hardware(self):
        driver = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/luna_gpon.c'
        construct = driver.read_text().split('static int __init rtl9602c_gpon_construct(void)', 1)[1]
        condition = construct.index('!rtl9602c_panel_declared(np)')
        refusal = construct.index('return -ENODEV;', condition)
        self.assertIn('IS_ENABLED(CONFIG_RTL9602C_SWITCH_PANEL)', construct[:condition])
        self.assertLess(refusal, construct.index('luna_pbo_regions_from_dt(np)'))
        self.assertLess(refusal, construct.index('irq_of_parse_and_map(np, 0)'))
        self.assertLess(refusal, construct.index('gpon_base = ioremap('))

    def test_switch_panel_ownership(self):
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        with tempfile.TemporaryDirectory(prefix='panel-owner-') as temporary:
            p = Path(temporary)
            target = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
            gpon = (target / 'luna_gpon.c').read_text()
            states = []
            for name in ('gpon_led_pon_set', 'gpon_led_los_set'):
                code = gpon[gpon.index('static void ' + name + '('):]
                states.append(code[:code.index('\n}\n') + 3])
            (p / 'panel_gpon_state.inc').write_text('\n'.join(states))
            sources = ['-I' + str(p), '-I' + str(target), str(ROOT / 'tools/tenda-hg1/panel_owner_test.c')]
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-sign-compare', '-Wno-missing-field-initializers']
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
