#!/usr/bin/env python3
"""Execute actual MAC startup failures with a DMA memory ownership boundary."""
from pathlib import Path
import os
import re
import resource
import subprocess
import tempfile
import unittest

from test_tx_lifetime import function

ROOT = Path(__file__).resolve().parents[2]
ETH = Path('target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek')


class NicStartupTests(unittest.TestCase):
    def test_failed_startup_ownership(self):
        origin = Path(os.environ.get('HG1_STARTUP_SOURCE_TREE', ROOT))
        source = (origin/ETH/'rtl9602c_eth.c').read_text()
        gpon = (origin/ETH/'luna_gpon.c').read_text()
        family = (origin/ETH/'luna_eth.c').read_text()
        registers = (ROOT/ETH/'luna_eth_regs.h').read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-nic-startup-') as name:
            tmp = Path(name)
            start = function(source, 'rtl9602c_eth_hw_start')
            (tmp/'driver_startup.inc').write_text(
                (function(source, 'rtl9602c_soft_reset')
                 if 'rtl9602c_soft_reset(' in start else '') + start +
                function(source, 'rtl9602c_eth_stop'))
            show = function(source, 'rtl9602c_ethdump_show')
            # Compile the actual early diagnostic guards. A sentinel replaces
            # the remainder so a missing guard fails before a ring/MMIO read.
            prefix = show[:show.index('\n\tfor (i = 0;')]
            (tmp/'diagnostic_guard.inc').write_text(prefix +
                '\n (void)i; (void)own; (void)hwfilled; CHECK(false); return 0;\n}\n')
            (tmp/'family_startup.inc').write_text(function(family, 'eth_hw_start'))
            helpers = [function(gpon, 'luna_resume_poll')]
            for n in ('begin', 'abort', 'end'):
                sig = ('int' if n == 'begin' else 'void')+' luna_gpon_nic_reset_'+n
                match = re.search(r'^'+re.escape(sig)+r'\(void\)\n\{.*?^\}', gpon, re.M | re.S)
                if match:
                    helpers.append(match.group(0)+'\n')
            (tmp/'gpon_reset.inc').write_text('\n'.join(helpers))
            # These are the production register definitions, including aliases.
            definitions = []
            for text in (registers, source):
                for line in text.splitlines():
                    match = re.match(r'#define\s+(\w+)', line)
                    if match and (match[1].startswith('R_') or match[1] in (
                        'DMA_BUS_WINDOW', 'TH_ON_VAL', 'TH_OFF_VAL', 'IMR_RX_BITS',
                        'IMR0_TX_BITS', 'RCR_STOCK', 'IOCMD_UBOOT', 'IOCMD1_UBOOT',
                        'POLL_INTERVAL', 'REKICK_INTERVAL')):
                        definitions.append(line)
            (tmp/'startup_registers.inc').write_text('\n'.join(definitions)+'\n')
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                     '-Wno-unused-parameter', '-ffunction-sections', '-fdata-sections',
                     '-Wl,--gc-sections', '-I'+str(tmp)]
            if (origin != ROOT and
                    'rtl9602c_soft_reset(ep)' not in function(source, 'rtl9602c_eth_hw_start')):
                # Old startup does not call the reset read/delay adapters;
                # keep the counterexample focused on its actual DMA free.
                flags.extend(['-DHG1_STARTUP_BEFORE', '-Wno-unused-function'])
            test = ROOT/'tools/tenda-hg1/nic_startup_test.c'
            host = tmp/'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=all',
                            *flags, str(test), '-o', str(host)], check=True)

            def no_core():
                resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

            subprocess.run([str(host)], check=True, timeout=45, preexec_fn=no_core)
            cc = ROOT/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp/'mips'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-fno-pic',
                            '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            '-Wl,--section-start=.bss=0x500000', '-msoft-float',
                            '-mips32', '-mfix-rlx', '-mno-branch-likely',
                            '-fno-schedule-insns2', *flags, str(test),
                            str(ROOT/'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True,
                           timeout=45, preexec_fn=no_core)


if __name__ == '__main__':
    unittest.main()
