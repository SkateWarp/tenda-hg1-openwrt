#!/usr/bin/env python3
"""Run the production OMCI packet interpreter natively and on big-endian MIPS."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
GPON = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'


class OmciPacketTests(unittest.TestCase):
    def test_packet_interpreter(self):
        with tempfile.TemporaryDirectory(prefix='hg1-omci-packets-') as name:
            tmp = Path(name)
            (tmp / 'linux').mkdir()
            (tmp / 'linux/types.h').write_text('''#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef uint64_t u64; typedef int8_t s8; typedef int16_t s16;
typedef int32_t s32; typedef int64_t s64;
''')
            (tmp / 'linux/string.h').write_text('#include <string.h>\n')
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                     '-I' + str(tmp), '-I' + str(GPON)]
            sources = [str(ROOT / 'tools/tenda-hg1/omci_packet_test.c'),
                       str(GPON / 'gpon_omci_packet.c')]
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
                            '-mno-abicalls', '-G0', '-Wl,-e,_start', '-msoft-float',
                            '-mips32', '-mfix-rlx', '-mno-branch-likely',
                            '-fno-schedule-insns2', *flags, *sources,
                            str(ROOT / 'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')))
            trace = tmp / 'qemu.log'
            result = subprocess.run(['qemu-mips', '-cpu', '4Kc', '-d', 'in_asm',
                                     '-D', str(trace), str(mips)], timeout=45,
                                    preexec_fn=no_core)
            if result.returncode:
                print('\n'.join(trace.read_text().splitlines()[-70:]))
                result.check_returncode()


if __name__ == '__main__':
    unittest.main()
