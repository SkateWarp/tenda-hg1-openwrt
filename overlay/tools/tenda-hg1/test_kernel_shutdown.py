#!/usr/bin/env python3
"""Execute production shutdown owners with native and MIPS kernel boundaries."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest

from test_tx_lifetime import function

ROOT = Path(__file__).resolve().parents[2]
ETH = ROOT/'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'


def no_core():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


class KernelShutdownTests(unittest.TestCase):
    def run_boundary(self, gpon, feature, loop=False):
        with tempfile.TemporaryDirectory(prefix='hg1-shutdown-') as directory:
            tmp = Path(directory)
            if loop:
                source = (ETH/'luna_loop.c').read_text()
                start = source.index('void luna_loop_start(')
                end = source.index('EXPORT_SYMBOL_GPL(luna_loop_shutdown);', start)
                (tmp/'production_loop_shutdown.inc').write_text(source[start:end])
            elif gpon:
                body = Path(os.environ.get('HG1_SHUTDOWN_GPON_INC', ETH/'luna_shutdown.inc'))
                (tmp/'production_gpon_shutdown.inc').write_text(
                    '#define hg1_huawei_cancel_work hg1_huawei_shutdown\n' +
                    function((ETH/'luna_gpon.c').read_text(), 'luna_uni_apply_close') +
                    body.read_text())
            else:
                source = (ETH/'rtl9602c_eth.c').read_text()
                napi = Path(os.environ.get('HG1_SHUTDOWN_NAPI_SOURCE', ETH/'rtl9602c_eth.c')).read_text()
                (tmp/'production_nic_shutdown.inc').write_text(
                    function(source, 'rtl9602c_eth_tx_rekick') +
                    function(napi, 'rtl9602c_eth_napi_poll') +
                    (ETH/'rtl9602c_shutdown.inc').read_text())
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                     '-Wno-unused-parameter', '-Wno-unused-function',
                     '-Wno-unused-but-set-variable', '-ffunction-sections',
                     '-fdata-sections', '-Wl,--gc-sections', '-I'+str(tmp)]
            if feature:
                flags.append('-DCONFIG_LUNA_HG1_OPTICS' if gpon else '-DCONFIG_GPON_FLOW_OFFLOAD')
            fixture = ROOT/'tools/tenda-hg1'/('loop_shutdown_test.c' if loop else 'gpon_shutdown_test.c' if gpon else 'nic_shutdown_test.c')
            host = tmp/'host'
            subprocess.run(['cc', '-no-pie', '-pthread', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=all', *flags, str(fixture),
                            '-o', str(host)], check=True)
            subprocess.run([str(host)], check=True, timeout=30, preexec_fn=no_core)
            cc = ROOT/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp/'mips'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-fno-pic',
                            '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            '-Wl,--section-start=.bss=0x500000', '-msoft-float',
                            '-mips32', '-mfix-rlx', '-mno-branch-likely',
                            '-fno-schedule-insns2', '-DHG1_SHUTDOWN_MIPS',
                            *flags, str(fixture),
                            str(ROOT/'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True,
                           timeout=30, preexec_fn=no_core)

    def test_loop_owner(self):
        self.run_boundary(False, False, loop=True)

    def test_gpon_owner(self):
        for optics in (False, True):
            with self.subTest(optics=optics):
                self.run_boundary(True, optics)

    def test_mac_owner_and_late_napi_completion(self):
        for offload in (False, True):
            with self.subTest(offload=offload):
                self.run_boundary(False, offload)


if __name__ == '__main__':
    unittest.main()
