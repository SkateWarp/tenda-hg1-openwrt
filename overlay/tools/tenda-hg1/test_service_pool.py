#!/usr/bin/env python3
"""Execute production GPON service ownership code at failed hardware boundaries."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ETH = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'


class ServicePoolTests(unittest.TestCase):
    def test_partial_install_retirement_and_handoff(self):
        source = (ETH / 'luna_gpon.c').read_text()
        with tempfile.TemporaryDirectory(prefix='hg1-service-pool-') as name:
            tmp = Path(name)
            # Extract actual driver functions, without keeping a test-only copy
            # that can silently diverge from the firmware implementation.
            signatures = [
                'static int luna_data_offload_quiesce(bool wait)',
                'static int luna_flow_pages_idle(u8 flow)',
                'static int gpon_ds_cam_clean(unsigned int f)',
                'static u8 luna_tcont_phys_qid(u8 tcont)',
                'static u8 luna_svc_flow(unsigned int i)',
                'static u8 luna_svc_qid(unsigned int i)',
                'static void luna_queue_arm(u8 qid)',
                'static int gpon_install_tcont(u8 tcont, u16 alloc)',
                'static bool luna_data_dirty(void)',
                'bool luna_gpon_data_ready(void)',
                'bool luna_gpon_receive_ready(void)',
                'u8 luna_gpon_svc_flow(int vid)',
                'static void luna_data_suspend(void)',
                'static int luna_stage_error(const char **phase, const char *where, int error)',
                'static void luna_stage_record(const char *phase, const char *wait, int error, u8 dirty)',
                'static u8 luna_data_dirty_mask(void)',
                'static int luna_data_retire_stage(const char **phase, const char **wait)',
                'static int luna_data_retire(void)',
                'static int luna_quiesce_finish_stage(int prior_error, const char **phase)',
                'static int onu_sn_set(const char *val, const struct kernel_param *kp)',
                'static int gpon_alloc_cam_clear_others(u8 keep)',
            ]
            start = source.index('static struct luna_stage_failure {')
            end = source.index('} luna_stage_first;', start) + len('} luna_stage_first;')
            functions = [source[start:end]]
            for signature in signatures:
                start = source.index(signature + '\n{')
                end = source.index('\n}\n', start) + 3
                functions.append(source[start:end])
            packet = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon/gpon_omci_vlan.h'
            for filename, signature in [
                (packet, 'static inline int gpon_vlan_frame_vid('),
                (ETH / 'luna_gpon_nic.h', 'static inline bool luna_wan_control_frame('),
                (ETH / 'luna_wan_vlan.h', 'static inline u8 luna_wan_tx_flow('),
            ]:
                header = filename.read_text()
                start = header.index(signature)
                end = header.index('\n}\n', start) + 3
                functions.append(header[start:end])
            (tmp / 'driver_functions.inc').write_text('\n'.join(functions))
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra',
                     '-Wno-unused-parameter', '-Wno-unused-variable',
                     '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                     '-I'+str(tmp), '-I'+str(ETH)]
            test = str(ROOT / 'tools/tenda-hg1/service_pool_test.c')
            host = tmp / 'host'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=all',
                            *flags, test, '-o', str(host)], check=True)
            subprocess.run([str(host)], check=True, timeout=45)
            cc = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp / 'mips'
            subprocess.run([str(cc), '-DHG1_SERVICE_MIPS', '-static', '-nostdlib',
                            '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
                            '-fno-pic', '-mno-abicalls', '-G0', '-Wl,-e,_start',
                            # QEMU 4.2 cannot load an unaligned, file-empty BSS
                            # segment. Align the freestanding test's BSS only.
                            '-Wl,--section-start=.bss=0x500000',
                            '-msoft-float', '-mips32', '-mfix-rlx',
                            '-mno-branch-likely', '-fno-schedule-insns2', *flags,
                            test, str(ROOT/'tools/tenda-hg1/mips_test_runtime.c'),
                            '-lgcc', '-o', str(mips)], check=True,
                           env=dict(os.environ, STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True, timeout=45)


if __name__ == '__main__':
    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
    unittest.main()
