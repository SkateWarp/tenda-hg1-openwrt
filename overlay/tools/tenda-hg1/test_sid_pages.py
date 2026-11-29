#!/usr/bin/env python3
"""Run the production SID sampler and polling helpers, including concurrent callers."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ETH = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
FLOW = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/flowcore'


class SidPageTests(unittest.TestCase):
    def test_polling_occupancy_and_serialization(self):
        driver = (ETH / 'luna_gpon.c').read_text()
        register = (FLOW / 'regtable.h').read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-sid-pages-') as name:
            tmp = Path(name)
            functions = []
            for source, signatures in (
                (register, ('static inline int gpon_ind_poll(',
                            'static inline int gpon_ind_go(')),
                (driver, ('static void pi_sid_page_reset(',
                          'static int pi_sid_page_cnt(',
                          'static int luna_flow_pages_idle(',
                          'static int luna_queue_drain_wait(u8 qid, const char **wait)\n{')),
            ):
                for signature in signatures:
                    start = source.index(signature)
                    end = source.index('\n}\n', start) + 3
                    functions.append(source[start:end])
            (tmp / 'page_functions.inc').write_text('\n'.join(functions))
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                     '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                     '-I' + str(tmp)]
            test = str(ROOT / 'tools/tenda-hg1/sid_page_test.c')
            host = tmp / 'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            '-pthread', *flags, test, '-o', str(host)], check=True)
            subprocess.run([str(host)], check=True, timeout=45)
            cc = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp / 'mips'
            subprocess.run([str(cc), '-DHG1_PAGE_MIPS', '-static', '-nostdlib',
                            '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
                            '-fno-pic', '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            '-Wl,--section-start=.bss=0x500000',
                            '-msoft-float', '-mips32', '-mfix-rlx',
                            '-mno-branch-likely', '-fno-schedule-insns2', *flags,
                            test, str(ROOT / 'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True, timeout=45)


if __name__ == '__main__':
    unittest.main()
