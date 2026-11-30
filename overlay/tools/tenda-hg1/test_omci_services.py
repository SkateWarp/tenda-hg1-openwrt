#!/usr/bin/env python3
"""Exercise production OMCI service graphs and priority mapping on native and big-endian MIPS."""
from pathlib import Path
import json
import os
import resource
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
CURRENT_GPON = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'
GPON = Path(os.environ.get('HG1_SERVICE_SOURCE_TREE', str(ROOT))) / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'


class OmciServiceTests(unittest.TestCase):
    def test_service_protocol_and_graph(self):
        self.run_service('omci_service_test.c')

    def test_queued_evto_reprovision(self):
        self.run_service('omci_queue_reprovision_test.c')

    def test_packet_adapter_publication_and_owned_resources(self):
        self.run_service('packet_adapter_test.c')

    def test_legacy_vlan_protocol_and_packet_policy(self):
        self.run_service('omci_legacy_test.c')

    def test_upstream_meter_application(self):
        self.run_service('omci_meter_test.c')

    def test_huawei_managed_entities(self):
        self.run_service('omci_huawei_test.c')

    def test_huawei_switch_registers(self):
        self.run_service('omci_uni_qos_test.c')

    def run_service(self, filename):
        with tempfile.TemporaryDirectory(prefix='hg1-omci-services-') as name:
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
            if filename == 'omci_mib_dump_test.c':
                header = tmp / 'linux/kernel.h'
                selected = '' if os.environ.get('HG1_MIB_DUMP_NO_HUAWEI') else '#define CONFIG_OLT_HUAWEI 1\n'
                header.write_text(header.read_text() + '\n#undef CONFIG_OLT_HUAWEI\n' + selected)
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
            if filename == 'omci_queue_reprovision_test.c':
                from test_omci_queue import DRIVER, queue_includes
                self.assertFalse(queue_includes((ROOT / DRIVER).read_text(), tmp, include_send=True))
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra',
                     '-Wno-unused-parameter', '-Wno-sign-compare', '-Wno-unused-function',
                     '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                     '-I' + str(tmp), '-I' + str(GPON), '-I' + str(CURRENT_GPON), '-I' + str(kernel / 'include'),
                     '-I' + str(ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'),
                     '-include', 'linux/kernel.h']
            if os.environ.get('HG1_SERVICE_MODELS_ONLY'):
                flags.append('-DHG1_SERVICE_MODELS_ONLY')
            sources = [str(ROOT / 'tools/tenda-hg1' / filename),
                       str(GPON / 'gpon_omci_me.c'), str(GPON / 'gpon_omci_core.c'),
                       str(CURRENT_GPON / 'gpon_omci_huawei.c'),
                       str(CURRENT_GPON / 'gpon_omci_packet.c'),
                       str(CURRENT_GPON / 'gpon_omci_policy.c'),
                       str(CURRENT_GPON / 'gpon_omci_runtime.c')]
            if filename == 'omci_meter_test.c':
                eth = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
                driver = (eth / 'luna_gpon.c').read_text()
                start = driver.index('#define LUNA_QID_RATE_MAX')
                end = driver.index('u8 luna_gpon_svc_flow(', start)
                qid = driver.index('static u8 luna_svc_qid(unsigned int i)\n{')
                regs = (eth / 'luna_gpon_regs.h').read_text().splitlines()
                registers = ['PI_PON_QID_CIR_RATE', 'PI_PON_QID_PIR_RATE', 'PI_QID_RATE_STRIDE']
                geometry = [next(line for line in regs if line.split()[:2] == ['#define', reg])
                            for reg in registers]
                (tmp / 'meter_driver.inc').write_text('\n'.join(geometry) + '\n' +
                    driver[qid:driver.index('\n}', qid) + 2] + '\n' + driver[start:end])
            if filename == 'omci_uni_qos_test.c':
                (tmp / 'linux/timekeeping.h').write_text('#pragma once\n')
                eth = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
                flags += ['-I' + str(CURRENT_GPON.parent / 'flowcore')]
                sources += [str(eth / 'rtl9602c_uni_qos.c')]
            host = tmp / 'host'
            host_flags = ['-pthread'] if filename == 'mib_device_test.c' else []
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined', *host_flags,
                            *flags, *sources, '-o', str(host)], check=True)
            if filename == 'mib_device_test.c' and os.environ.get('HG1_MIB_DEVICE_BINARY'):
                shutil.copy2(host, os.environ['HG1_MIB_DEVICE_BINARY'])
            result = subprocess.run([str(host)], timeout=45, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True,
                                    preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_CORE, (0, 0)))
            if result.returncode:
                print(result.stdout)
                result.check_returncode()
            records = [json.loads(line) for line in result.stdout.splitlines() if line.startswith('{')]
            if filename == 'omci_legacy_test.c':
                self.assertEqual(len(records), 1)
                self.assertTrue(records[0]['compiled'])
                self.assertFalse(records[0]['packet_engine_active'])
                self.assertEqual(records[0]['legacy'], [dict(inst=42, tci=0xb1f4, upstream_mode=2, downstream_mode=1)])
                self.assertEqual(records[0]['routes'][0]['legacy'], [0,None,None,None,None])
            if filename == 'omci_service_test.c' and not os.environ.get('HG1_SERVICE_MODELS_ONLY'):
                self.assertEqual(len(records), 4)
                joined = records.pop(1)
                self.assertEqual(joined['driver_instance'], '0000000011223344')
                self.assertEqual(joined['policy_generation'], '000000000000000b')
                self.assertEqual(joined['routes'][0]['installed_flow'], 5)
                self.assertIn(dict(flow=5, gem=500), joined['downstream_cam']['bindings'])
                if os.environ.get('HG1_SERVICE_JOIN_FIXTURE'):
                    Path(os.environ['HG1_SERVICE_JOIN_FIXTURE']).write_text(json.dumps(joined) + '\n')
                self.assertTrue(records[0]['compiled'])
                self.assertFalse(records[0]['packet_engine_active'])
                self.assertEqual(records[0]['routes'][0]['gem'], 500)
                self.assertEqual(records[0]['routes'][0]['uni_class'], 329)
                self.assertEqual(len(records[0]['programs'][0]['rows']), 4)
                self.assertFalse(records[1]['compiled'])
                self.assertEqual(records[1]['error'], -28)
                self.assertEqual(len(records[1]['routes']), 64)
                self.assertFalse(records[2]['available'])
                self.assertEqual(records[2]['error'], -19)
                cam = [record['downstream_cam'] for record in records]
                self.assertEqual(cam[0], dict(ready=True, epoch='0000000000000002',
                    bindings=[dict(flow=5, gem=389), dict(flow=77, gem=261)]))
                self.assertEqual(cam[1], dict(ready=True, epoch='0000000000000005',
                    bindings=[dict(flow=5, gem=389), dict(flow=31, gem=261),
                              dict(flow=77, gem=261)]))
                self.assertEqual(cam[2], dict(ready=False, epoch=cam[1]['epoch'],
                                              bindings=[]))
                if os.environ.get('HG1_SERVICE_FIXTURE'):
                    # A synthetic MIB run through the actual proc formatter.
                    # This is browser test data, never an OLT observation.
                    Path(os.environ['HG1_SERVICE_FIXTURE']).write_text(
                        json.dumps(records[0], indent=2) + '\n')
            print('\n'.join(line for line in result.stdout.splitlines() if not line.startswith('{')))
            cc = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp / 'mips'
            subprocess.run([str(cc), '-static', '-nostdlib', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-fno-pic',
                            '-mno-abicalls', '-G0', '-Wl,-e,_start', '-Wl,--section-start=.bss=0x500000', '-msoft-float',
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
