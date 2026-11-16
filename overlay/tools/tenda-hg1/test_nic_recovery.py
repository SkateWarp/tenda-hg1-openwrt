#!/usr/bin/env python3
"""Run the actual GMAC recovery worker with owned DMA and a timed reset bit."""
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


class NicRecoveryTests(unittest.TestCase):
    def test_reset_completion_and_retained_dma(self):
        origin = Path(os.environ.get('HG1_RECOVERY_SOURCE_TREE', ROOT))
        source = (origin/ETH/'rtl9602c_eth.c').read_text()
        current = (ROOT/ETH/'rtl9602c_eth.c').read_text()
        gpon = (origin/ETH/'luna_gpon.c').read_text()
        registers = (ROOT/ETH/'luna_eth_regs.h').read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-nic-recovery-') as name:
            tmp = Path(name)
            names = ('tx_slot', 'otx_slot', 'rtl9602c_eth_recover_work',
                     'rtl9602c_eth_open', 'rtl9602c_eth_wan_open')
            # Historical workers used an inline poll; newer predecessors also
            # need their own unchanged reset helper for the negative control.
            (tmp/'driver_recovery.inc').write_text(
                (function(source, 'rtl9602c_soft_reset')
                 if 'static int rtl9602c_soft_reset(' in source else '') +
                ''.join(function(source, n) for n in names))
            helpers = [function(gpon, 'luna_resume_poll')]
            for name in ('begin', 'abort', 'end'):
                signature = ('int' if name == 'begin' else 'void') + ' luna_gpon_nic_reset_' + name
                match = re.search(r'^'+re.escape(signature)+r'\(void\)\n\{.*?^\}',
                                  gpon, re.M | re.S)
                if match:
                    helpers.append(match.group(0)+'\n')
            (tmp/'gpon_reset.inc').write_text('\n'.join(helpers))
            definitions = []
            for macro in ('TX_RING_SIZE', 'RX_BUF_SIZE', 'R_CMD'):
                definitions.append(re.search(r'^#define\s+'+macro+r'\s+[^\n]+',
                                             registers, re.M).group(0))
            definitions.append(re.search(r'^#define\s+OTX_RING_SIZE\s+[^\n]+',
                                         current, re.M).group(0))
            (tmp/'recovery_registers.inc').write_text('\n'.join(definitions)+'\n')
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                     '-Wno-unused-parameter', '-ffunction-sections', '-fdata-sections',
                     '-Wl,--gc-sections', '-I'+str(tmp)]
            if origin != ROOT and 'ep->closing = true;' not in function(source, 'rtl9602c_eth_recover_work'):
                flags.append('-DHG1_RECOVERY_BEFORE')
            if 'void luna_gpon_nic_reset_abort(' in gpon:
                flags.append('-DHG1_NIC_ABORT_SUPPORT')
            test = ROOT/'tools/tenda-hg1/nic_recovery_test.c'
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
