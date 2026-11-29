#!/usr/bin/env python3
"""Exercise production OMCI messages and ME 171 on native and big-endian MIPS."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
GPON = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'


class OmciVlanTests(unittest.TestCase):
    def test_me171_protocol_and_model(self):
        with tempfile.TemporaryDirectory(prefix='hg1-omci-vlan-') as name:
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
            # Use Linux's actual config expansion, including undefined options.
            kernel = ROOT / 'build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63'
            (tmp / 'linux/kernel.h').write_text('''#pragma once
#include <stddef.h>
#include <stdio.h>
#include <linux/kconfig.h>
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define fallthrough __attribute__((fallthrough))
int scnprintf(char *buf, size_t size, const char *fmt, ...);
''')
            (tmp / 'linux/string.h').write_text('#include <string.h>\n')
            # Linux's non-reflected CRC primitive; protocol framing and MIC
            # selection/stamping remain the production implementations.
            (tmp / 'linux/crc32.h').write_text('''#pragma once
#include <linux/types.h>
static inline u32 crc32_be(u32 crc, const u8 *p, size_t n) {
    while (n--) {
        crc ^= (u32)*p++ << 24;
        for (unsigned int b = 0; b < 8; b++)
            crc = (crc << 1) ^ ((crc & 0x80000000u) ? 0x04c11db7u : 0);
    }
    return crc;
}
static inline u32 crc32_le(u32 crc, const u8 *p, size_t n) {
    while (n--) {
        crc ^= *p++;
        for (unsigned int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return crc;
}
''')
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra',
                     '-Wno-unused-parameter', '-Wno-sign-compare',
                     '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-Wl,--wrap=malloc',
                     '-I' + str(tmp), '-I' + str(GPON), '-I' + str(kernel / 'include'),
                     '-include', 'linux/kernel.h']
            sources = [str(ROOT / 'tools/tenda-hg1/omci_vlan_test.c'),
                       str(GPON / 'gpon_omci_me.c'), str(GPON / 'gpon_omci_core.c'),
                       str(GPON / 'gpon_omci_huawei.c')]
            host = tmp / 'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            *flags, *sources, '-o', str(host)], check=True)
            subprocess.run([str(host)], check=True, timeout=45)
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
            def no_core():
                resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            result = subprocess.run(['qemu-mips', '-cpu', '4Kc', '-d', 'in_asm',
                                     '-D', str(trace), str(mips)], timeout=45,
                                    preexec_fn=no_core)
            if result.returncode:
                print('\n'.join(trace.read_text().splitlines()[-70:]))
                result.check_returncode()


if __name__ == '__main__':
    unittest.main()
