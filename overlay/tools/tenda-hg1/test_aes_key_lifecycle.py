#!/usr/bin/env python3
"""Run production key exchange and register transactions with injected faults."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ETH = Path(os.environ.get('HG1_AES_SOURCE_TREE', str(ROOT))) / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
CURRENT_ETH = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
GPON = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'


class AesKeyLifecycleTests(unittest.TestCase):
    def test_wire_exchange_register_faults_and_retry(self):
        driver = (ETH / 'luna_gpon.c').read_text()
        for op in ('ploam_tx', 'rng', 'aes_stage_key', 'aes_cancel_switch', 'aes_arm_switch'):
            self.assertRegex(driver, r'\.' + op + r'\s*=\s*luna_op_' + op)
        self.assertIn('gpon_ploam_poll_provision(&luna_ploam,', driver)
        with tempfile.TemporaryDirectory(prefix='hg1-key-lifecycle-') as name:
            tmp = Path(name)
            functions = []
            for signature in (
                'static int gpon_send_cpu_ploam(u8 queue, const u8 m[12])',
                'static int luna_op_ploam_tx(void *sh, u8 queue, const u8 m[GPON_PLOAM_US_LEN])',
                'static int luna_op_rng(void *sh, u8 *out, unsigned int len)',
                'static int luna_op_aes_stage_key(void *sh, const u8 key[16])',
                'static int luna_op_aes_cancel_switch(void *sh)',
                'static int luna_op_aes_arm_switch(void *sh, u32 superframe)',
                'static void luna_op_set_hw_onu_id(void *sh, u8 onu_id)',
                'bool luna_gpon_data_ready(void)',
                'bool luna_gpon_receive_ready(void)',
                'bool luna_gpon_ctrl_flow_ready(void)',
            ):
                start = driver.index(signature + '\n{')
                end = driver.index('\n}\n', start) + 3
                functions.append(driver[start:end])
            current_driver = (CURRENT_ETH / 'luna_gpon.c').read_text()
            # The freestanding runtime has no printf formatter. Native
            # sanitizers exercise the actual proc renderer and its locking;
            # both architectures execute the complete register sampler.
            for signature in ('static void luna_aes_seq_show(struct seq_file *s)',
                              'static int luna_aes_proc_show(struct seq_file *s, void *v)'):
                start = current_driver.index(signature + '\n{')
                end = current_driver.index('\n}\n', start) + 3
                functions.append('#ifndef __mips__\n' + current_driver[start:end] + '\n#endif')
            self.assertIn('luna_status_create("gpon_aes", 0400, luna_aes_proc_show);', current_driver)
            shutdown = (CURRENT_ETH / 'luna_shutdown.inc').read_text()
            self.assertIn('proc_remove(*node);', shutdown)
            self.assertIn('luna_status_remove();', shutdown)
            (tmp / 'key_driver.inc').write_text('\n'.join(functions))
            (tmp / 'linux').mkdir()
            (tmp / 'linux/types.h').write_text('''#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef uint64_t u64; typedef int32_t s32;
''')
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                     '-Wno-unused-parameter', '-ffunction-sections', '-fdata-sections',
                     '-Wl,--gc-sections', '-I' + str(tmp), '-I' + str(ETH), '-I' + str(CURRENT_ETH), '-I' + str(GPON)]
            if os.environ.get('HG1_AES_REJECTED_FIRST') == '1':
                flags.append('-DHG1_AES_REJECTED_FIRST')
            sources = [str(ROOT / 'tools/tenda-hg1/aes_key_lifecycle_test.c'),
                       str(GPON / 'gpon_ploam.c'), str(GPON / 'gpon_sn.c'),
                       str(GPON / 'gpon_gem_us.c')]
            host = tmp / 'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            *flags, *sources, '-o', str(host)], check=True)
            def no_core():
                resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            subprocess.run([str(host)], check=True, timeout=45, preexec_fn=no_core)
            cc = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp / 'mips'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-fno-pic',
                            '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            '-Wl,--section-start=.bss=0x500000',
                            '-msoft-float', '-mips32', '-mfix-rlx', '-mno-branch-likely',
                            '-fno-schedule-insns2', *flags, *sources,
                            str(ROOT / 'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True, timeout=45,
                           preexec_fn=no_core)


if __name__ == '__main__':
    unittest.main()
