#!/usr/bin/env python3
"""Execute the production passive downstream sampler and proc renderer."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest
from test_tx_lifetime import function

ROOT=Path(__file__).resolve().parents[2]
ETH=ROOT/'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'

class DownstreamObservationTests(unittest.TestCase):
    def test_read_boundary_fields_and_lifecycle(self):
        source=(ETH/'luna_gpon.c').read_text()
        node = 'luna_status_create("gpon_rx_pipeline", 0400, luna_ds_proc_show);'
        self.assertIn(node, source)
        status_setup = source.index('luna_status_create("gpon_vlan"')
        self.assertLess(source.index(node, status_setup),
                        source.index('if (IS_ENABLED(CONFIG_LUNA_PROC_DIAG)) {', status_setup))
        shutdown = (ETH / 'luna_shutdown.inc').read_text()
        self.assertIn('proc_remove(*node);', shutdown)
        self.assertIn('luna_status_remove();', shutdown)
        with tempfile.TemporaryDirectory(prefix='hg1-ds-observe-') as td:
            tmp=Path(td)
            (tmp/'ds_proc.inc').write_text(function(source,'luna_ds_seq_show')+function(source,'luna_ds_proc_show'))
            flags=['-std=gnu11','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-parameter',
                   '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-I'+str(tmp),'-I'+str(ETH)]
            sources=[str(ROOT/'tools/tenda-hg1/ds_observe_test.c')]
            host=tmp/'host'
            subprocess.run(['cc','-no-pie','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                            *flags,*sources,'-o',str(host)],check=True)
            subprocess.run([str(host)],check=True,timeout=45)
            cc=ROOT/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips=tmp/'mips'
            subprocess.run([str(cc),'-static','-nostdlib','-ffreestanding','-fno-builtin','-fno-stack-protector',
                '-fno-pic','-mno-abicalls','-G0','-Wl,-e,_start','-Wl,--section-start=.bss=0x500000',
                '-msoft-float','-mips32','-mfix-rlx','-mno-branch-likely','-fno-schedule-insns2',*flags,*sources,
                str(ROOT/'tools/tenda-hg1/mips_test_runtime.c'),'-lgcc','-o',str(mips)],check=True,
                env=dict(os.environ,STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips','-cpu','4Kc',str(mips)],check=True,timeout=45)

if __name__=='__main__':
    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
    unittest.main()
