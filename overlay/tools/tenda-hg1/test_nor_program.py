#!/usr/bin/env python3
"""Run the actual NOR core and MTD program functions on an independent chip model."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]
NOR=ROOT/'target/linux/realtek-luna/files-6.18/drivers/mtd/devices'

class NorProgramTests(unittest.TestCase):
    def test_actual_core_and_mtd_program_on_both_architectures(self):
        resource.setrlimit(resource.RLIMIT_CORE,(0,0))
        source=Path(os.environ.get('HG1_NOR_PROGRAM_SOURCE_FILE',str(NOR/'luna_nor.c'))).read_text()
        constants=source[source.index('#define OP_WREN'):source.index('enum luna_nor_transfer_failure {')]
        structs=source[source.index('enum luna_nor_transfer_failure {'):source.index('/* The captured HG1 loader')]
        errors=source[source.index('static int hg1_error('):source.index('static int read_sr(')]
        transfer=source[source.index('static int hg1_transfer('):source.index('static int hg1_error(')]
        writer=source[source.index('/* Preserve the first failure in RAM.'):source.index('static ssize_t program_fault_show(')]
        erase=source[source.index('static int luna_nor_erase('):source.index('static int luna_nor_erase_rom(')]
        with tempfile.TemporaryDirectory(prefix='hg1-nor-program-') as name:
            d=Path(name)
            (d/'nor_program_adapter.h').write_text(constants+structs+transfer+errors+writer+erase)
            flags=['-std=gnu11','-O1','-g','-ffunction-sections','-fdata-sections',
                '-I'+str(d),'-I'+str(NOR),str(ROOT/'tools/tenda-hg1/nor_program_test.c'),
                str(NOR/'hg1_nor_core.c'),'-Wl,--gc-sections']
            native=d/'native'
            subprocess.run(['cc','-no-pie','-fsanitize=address,undefined']+flags+['-o',str(native)],check=True)
            subprocess.run([str(native)],check=True,timeout=30)
            compilers=list((ROOT/'staging_dir').glob('toolchain-mips_mips32_gcc-*_musl/bin/mips-openwrt-linux-musl-gcc'))
            self.assertEqual(len(compilers),1,'Expected one prepared Lexra-capable community toolchain')
            cc=compilers[0]
            mips=d/'mips'
            subprocess.run([str(cc),'-static','-nostdlib','-ffreestanding','-fno-builtin',
                # Keep a BSS-only writable segment page-aligned for older
                # qemu-user ELF loaders. This is a standalone test link only.
                '-fno-stack-protector','-fno-pic','-mno-abicalls','-G0','-Wl,-e,_start,-Tdata=0x01000000',
                str(ROOT/'tools/tenda-hg1/mips_test_runtime.c'),'-msoft-float','-mips32',
                '-mfix-rlx','-mno-branch-likely','-fno-schedule-insns2']+flags+['-o',str(mips)],
                env=dict(os.environ,STAGING_DIR=str(ROOT/'staging_dir/target-mips_mips32_musl')),check=True)
            subprocess.run(['qemu-mips','-cpu','4Kc',str(mips)],check=True,timeout=30)

if __name__=='__main__':
    unittest.main()
