#!/usr/bin/env python3
"""Run the production HG1 RX loop with DMA/stack boundaries and real OMCI."""
from pathlib import Path
from test_tx_lifetime import function
import os
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ETH = Path('target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek')
FLOW = Path('target/linux/gpon-common/files-6.18/drivers/net/flowcore')
GPON = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'


class RxIngressTests(unittest.TestCase):
    def test_driver_ingress_and_omci_isolation(self):
        source_root = Path(os.environ.get('HG1_RX_SOURCE_TREE', ROOT))
        driver = (source_root / ETH / 'rtl9602c_eth.c').read_text()
        signature = 'static int rtl9602c_eth_rx('
        start = driver.index(signature)
        end = driver.index('\n}\n', start) + 3
        with tempfile.TemporaryDirectory(prefix='hg1-rx-ingress-') as name:
            tmp = Path(name)
            retire = ''
            if 'static void rtl9602c_eth_rx_retire_completed(' in driver:
                rstart = driver.index('static void rtl9602c_eth_rx_retire_completed(')
                rend = driver.index('\n}\n', rstart) + 3
                retire = driver[rstart:rend]
            publish=function(driver,'rtl9602c_eth_rx_return') if retire else ''
            policy=function(driver,'hg1_omci_packet_policy') if 'static bool hg1_omci_packet_policy(' in driver else ''
            (tmp / 'driver_rx.inc').write_text(publish + retire + policy + driver[start:end])
            family=(ROOT/ETH/'luna_eth_regs.h').read_text()
            (tmp/'rx_publish.inc').write_text(function(family,'luna_rx_rearm')+function(family,'luna_rx_arm'))
            (tmp / 'linux').mkdir()
            (tmp / 'linux/types.h').write_text('''#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef uint64_t u64; typedef int8_t s8; typedef int16_t s16;
typedef int32_t s32; typedef int64_t s64;
''')
            (tmp / 'linux/minmax.h').write_text('''#pragma once
#define min(a,b) ((a)<(b)?(a):(b))
''')
            (tmp / 'linux/kernel.h').write_text('''#pragma once
#include <stddef.h>
#include <stdio.h>
#include <linux/kconfig.h>
#define min_t(t,a,b) ((t)(a)<(t)(b)?(t)(a):(t)(b))
#define fallthrough __attribute__((fallthrough))
int scnprintf(char *buf, size_t size, const char *fmt, ...);
''')
            (tmp / 'linux/string.h').write_text('#include <string.h>\n')
            (tmp / 'linux/crc32.h').write_text('''#pragma once
#include <linux/types.h>
static inline u32 crc32_be(u32 crc,const u8 *p,size_t n) {
    while(n--) { crc^=(u32)*p++<<24;
        for(unsigned i=0;i<8;i++) crc=(crc<<1)^((crc&0x80000000u)?0x04c11db7u:0); }
    return crc;
}
static inline u32 crc32_le(u32 crc,const u8 *p,size_t n) {
    while(n--) { crc^=*p++;
        for(unsigned i=0;i<8;i++) crc=(crc>>1)^((crc&1)?0xedb88320u:0); }
    return crc;
}
''')
            kernel = ROOT / 'build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63'
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra',
                     '-Wno-unused-parameter', '-Wno-sign-compare',
                     '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                     '-I'+str(tmp), '-I'+str(source_root/FLOW), '-I'+str(GPON),
                     '-I'+str(ROOT/ETH),
                     '-I'+str(ROOT/FLOW),
                     '-I'+str(kernel/'include'), '-include', 'linux/kernel.h']
            if source_root != ROOT:
                flags.append('-DHG1_RX_BEFORE')
            if retire:
                flags.append('-DHG1_RX_RETIRE')
            sources = [str(ROOT/'tools/tenda-hg1/rx_ingress_test.c'),
                       str(source_root/FLOW/'luna_gmac_logic.c'),
                       str(source_root/FLOW/'rtl9602c_l34_logic.c'),
                       str(GPON/'gpon_omci_core.c'), str(GPON/'gpon_omci_me.c')]
            sources += [str(GPON/name) for name in ('gpon_omci_packet.c', 'gpon_omci_policy.c', 'gpon_omci_runtime.c',
                                                        'gpon_omci_huawei.c')]
            host = tmp/'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=all',
                            '-pthread', '-DHG1_RX_THREADS',
                            *flags, *sources, '-o', str(host)], check=True)
            def no_core():
                resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            subprocess.run([str(host)], check=True, timeout=45, preexec_fn=no_core)
            cc = ROOT/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp/'mips'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-fno-pic',
                            '-mno-abicalls', '-G0', '-Wl,-e,_start', '-msoft-float',
                            '-mips32', '-mfix-rlx', '-mno-branch-likely',
                            '-fno-schedule-insns2', *flags, *sources,
                            str(ROOT/'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True,
                           timeout=45, preexec_fn=no_core)


if __name__ == '__main__':
    unittest.main()
