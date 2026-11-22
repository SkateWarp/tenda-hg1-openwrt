#!/usr/bin/env python3
"""Exercise the production OMCI queue and its consumers with bounded frames."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
DRIVER = Path('target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/luna_gpon.c')


def function(source, signature):
    start = source.index(signature + '\n{')
    return source[start:source.index('\n}', start) + 2] + '\n'


def queue_includes(source, tmp, include_send=False):
    start = source.index('#define LUNA_OMCI_QUEUE_LEN ')
    end = source.index('} luna_omci;', start) + len('} luna_omci;')
    state = source[start:end]
    (tmp / 'queue_state.inc').write_text(state + '\n')
    enqueue = function(source, 'int luna_omci_enqueue(void *cookie, const u8 *msg, unsigned int len)')
    send = function(source, 'static int luna_omci_send(const u8 *msg, int n)') if include_send else ''
    poll = function(source, 'static void luna_omci_poll(void)')
    (tmp / 'queue_functions.inc').write_text(enqueue + send + poll)
    return 'tx_sent, oversize;' not in state


class OmciQueueTests(unittest.TestCase):
    def test_held_length_and_queue_consumers(self):
        origin = Path(os.environ.get('HG1_OMCI_QUEUE_SOURCE_TREE', ROOT))
        source = (origin / DRIVER).read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-omci-queue-') as name:
            tmp = Path(name)
            before = queue_includes(source, tmp)
            (tmp / 'queue_fsm.inc').write_text(function(source, 'static void gpon_fsm_set_state(u8 st)'))
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra',
                     '-Wno-unused-parameter', '-Wno-unused-variable',
                     '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                     '-I'+str(tmp)]
            if before:
                flags.append('-DHG1_OMCI_QUEUE_BEFORE')
            test = str(ROOT / 'tools/tenda-hg1/omci_queue_test.c')
            host = tmp / 'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            *flags, test, '-o', str(host)], check=True)
            def no_core():
                resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            subprocess.run([str(host)], check=True, timeout=60, preexec_fn=no_core)
            cc = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp / 'mips'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-fno-pic',
                            '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            '-Wl,--section-start=.bss=0x500000',
                            '-msoft-float', '-mips32', '-mfix-rlx',
                            '-mno-branch-likely', '-fno-schedule-insns2',
                            *flags, test, str(ROOT / 'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True,
                           timeout=60, preexec_fn=no_core)


if __name__ == '__main__':
    unittest.main()
