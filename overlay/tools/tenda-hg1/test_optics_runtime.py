#!/usr/bin/env python3
"""Execute the actual optical kernel lifecycle with simulated hardware boundaries."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest
from test_tx_lifetime import function
ROOT=Path(__file__).resolve().parents[2]
SRC=ROOT/'package/utils/gpon-provision/src'
ETH=ROOT/'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
GPON=ROOT/'target/linux/gpon-common/files-6.18/drivers/net/gpon'
class OpticsRuntimeTests(unittest.TestCase):
    def test_lifecycle_and_failures(self):
        with tempfile.TemporaryDirectory(prefix='hg1-runtime-') as name:
            tmp=Path(name)
            out=tmp/'test'
            (tmp/'linux').mkdir()
            (tmp/'linux/types.h').write_text('#include <stdbool.h>\n')
            (tmp/'optical_worker.inc').write_text(function((ETH/'luna_gpon.c').read_text(), 'gpon_optical_work_fn'))
            if os.environ.get('HG1_OPTICS_OWNER'):
                (tmp/'luna_hg1_optics.inc').write_bytes(Path(os.environ['HG1_OPTICS_OWNER']).read_bytes())
            flags=['-std=gnu11','-O1','-g','-ffunction-sections','-fdata-sections',
                   '-Wl,--gc-sections','-I'+str(tmp),'-I'+str(SRC),'-I'+str(ETH),'-I'+str(GPON)]
            owner=Path(os.environ.get('HG1_OPTICS_OWNER',str(ETH/'luna_hg1_optics.inc')))
            owner_source = owner.read_text()
            if 'luna_hg1_recovery.inc' in owner_source:
                flags.append('-DHG1_OPTICAL_RECOVERY')
            if 'hg1_ddmi_fast_reads' in owner_source:
                flags.append('-DHG1_TEST_DDMI_TIMING')
            if 'hg1_ddmi_i2c_khz' in owner_source:
                flags.append('-DHG1_TEST_DDMI_RATES')
            if 'hg1_optics_probe_identity' in owner_source:
                flags.append('-DHG1_TEST_DDMI_OVER_1MHZ')
            if os.environ.get('HG1_OPTICS_TRACE_OUTPUT'):
                flags.append('-DHG1_OPTICS_TRACE_ONLY')
            sequence=os.environ.get('HG1_OPTICS_SEQUENCE',str(SRC/'hg1_optics_sequence.c'))
            sources=[str(ROOT/'tools/tenda-hg1/optics_runtime_test.c'),sequence,
                     str(GPON/'gpon_range_gate.c')]
            # Backend supplies the same checked byte-map functions; its unused
            # replay API is removed by --gc-sections.
            sources += [str(SRC/'hg1_optics_io.c')]
            subprocess.run(['cc','-no-pie','-fsanitize=address,undefined',*flags,*sources,'-o',str(out)],check=True)
            if os.environ.get('HG1_OPTICS_TRACE_OUTPUT'):
                result=subprocess.run([str(out)],check=True,timeout=60,capture_output=True)
                Path(os.environ['HG1_OPTICS_TRACE_OUTPUT']).write_bytes(result.stdout)
                return
            subprocess.run([str(out)],check=True,timeout=60)
            cc=ROOT/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            subprocess.run([str(cc),'-DHG1_RUNTIME_MIPS','-static','-nostdlib','-ffreestanding',
                '-fno-builtin','-fno-stack-protector','-fno-pic','-mno-abicalls','-G0','-Wl,-e,_start',
                '-msoft-float','-mips32','-mfix-rlx','-mno-branch-likely','-fno-schedule-insns2',
                *flags,*sources,str(ROOT/'tools/tenda-hg1/mips_test_runtime.c'),'-lgcc','-o',str(out)],
                check=True,env=dict(os.environ,STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips','-cpu','4Kc',str(out)],check=True,timeout=60)
if __name__=='__main__':
    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
    unittest.main()
