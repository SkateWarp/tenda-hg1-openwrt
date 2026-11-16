#!/usr/bin/env python3
"""Execute real NIC TX producers and completion checks with a DMA boundary."""
from pathlib import Path
import os
import re
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ETH = Path('target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek')
GPON = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'
FLOW = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/flowcore'


def function(source, name):
    match = re.search(r'^static (?:inline )?[^\n]*\b' + name +
                      r'\([^;{}]*\)\s*\{', source, re.M)
    if not match:
        raise ValueError('Missing production function: ' + name)
    start = match.start()
    brace = source.index('{', start)
    # Slot helpers have a one-line definition; other selected functions have
    # their closing brace in column zero. No replacement implementations.
    line_end = source.index('\n', brace)
    end = source.index('}', brace) + 1 if '}' in source[brace:line_end] else source.index('\n}', brace) + 2
    return source[start:end] + '\n'


class TxLifetimeTests(unittest.TestCase):
    def run_driver(self, generic):
        origin = Path(os.environ.get('HG1_TX_SOURCE_TREE', ROOT))
        source = (origin / ETH / ('luna_eth.c' if generic else 'rtl9602c_eth.c')).read_text()
        before = origin != ROOT
        suffix = 'tx_fence' if before else 'tx_idle'
        names = (['tx_slot', 'eth_tx_reclaim', 'eth_tx_frame',
                  'luna_eth_wan_xmit', 'luna_eth_omci_xmit', 'luna_eth_' + suffix]
                 if generic else ['tx_slot', 'tx_eor_slot', 'rtl9602c_eth_tx_reclaim',
                  'txd_word0_steered', 'txd_take_slot', 'txd_publish',
                  'rtl9602c_eth_wan_xmit', 'rtl9602c_eth_xmit', 'rtl9602c_eth_' + suffix])
        if not generic and 'static bool hg1_omci_packet_policy(' in source:
            names.insert(names.index('rtl9602c_eth_wan_xmit'), 'hg1_omci_packet_policy')
        regs = (ROOT / ETH / 'luna_eth_regs.h').read_text()
        count = int(re.search(r'^#define TX_RING_SIZE\s+(\d+)', regs, re.M).group(1))
        with tempfile.TemporaryDirectory(prefix='hg1-tx-lifetime-') as name:
            tmp = Path(name)
            (tmp / 'driver_tx.inc').write_text('\n'.join(function(source, n) for n in names))
            (tmp / 'linux').mkdir()
            (tmp / 'linux/types.h').write_text('''#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef uint64_t u64; typedef int8_t s8; typedef int16_t s16;
typedef int32_t s32; typedef int64_t s64;
''')
            (tmp / 'linux/minmax.h').write_text('#define min(a,b) ((a)<(b)?(a):(b))\n')
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra',
                     '-Wno-unused-parameter', '-Wno-unused-function',
                     '-Wno-unused-variable', '-ffunction-sections', '-fdata-sections',
                     '-Wl,--gc-sections', '-I'+str(tmp), '-I'+str(FLOW), '-I'+str(GPON), '-I'+str(ROOT/ETH),
                     '-DTX_RING_SIZE='+str(count)]
            if generic:
                flags.append('-DHG1_TX_GENERIC')
            if before:
                flags.append('-DHG1_TX_BEFORE')
            sources = [str(ROOT/'tools/tenda-hg1/tx_lifetime_test.c'),
                       str(FLOW/'luna_gmac_logic.c'), str(FLOW/'rtl9602c_l34_logic.c')]
            sources += [str(GPON/name) for name in ('gpon_omci_packet.c', 'gpon_omci_policy.c', 'gpon_omci_runtime.c')]
            host = tmp/'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            *flags, *sources, '-o', str(host)], check=True)
            def no_core():
                resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            subprocess.run([str(host)], check=True, timeout=60, preexec_fn=no_core)
            cc = ROOT/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp/'mips'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding',
                            '-DHG1_TX_MIPS', '-fno-builtin', '-fno-stack-protector',
                            '-fno-pic', '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            '-Wl,--section-start=.bss=0x500000',
                            '-msoft-float', '-mips32', '-mfix-rlx',
                            '-mno-branch-likely', '-fno-schedule-insns2',
                            *flags, *sources, str(ROOT/'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True,
                           timeout=60, preexec_fn=no_core)

    def test_rtl9602c_dma_completion_and_publication(self):
        self.run_driver(False)

    def test_family_dma_completion_and_publication(self):
        self.run_driver(True)


if __name__ == '__main__':
    unittest.main()
