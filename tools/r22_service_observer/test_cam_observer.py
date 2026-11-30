#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the standalone reader against the signed r22 binding implementation."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--mips-cc', help='also execute the freestanding big-endian MIPS fixture')
args = parser.parse_args()
here = Path(__file__).resolve().parent
overlay = here.parents[1] / 'overlay'
chip = overlay / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    (tmp / 'linux').mkdir()
    (tmp / 'linux/types.h').write_text('#include <stdint.h>\ntypedef uint64_t u64; typedef uint16_t u16; typedef uint8_t u8;\n')
    flags = ['-Wall', '-Wextra', '-Werror', '-O2', f'-I{tmp}', f'-I{chip}', str(here/'cam_observer_test.c')]
    subprocess.run(['cc', '-fsanitize=undefined', *flags, '-o', tmp/'native'], check=True)
    subprocess.run([tmp/'native'], check=True)
    if args.mips_cc:
        subprocess.run([args.mips_cc, '-march=mips32', '-msoft-float', '-G0', '-mno-abicalls',
                        '-fno-pic', '-ffreestanding', '-fno-builtin', '-nostdlib',
                        '-fno-stack-protector', '-static', '-EB', '-Wl,-e,_start', *flags,
                        overlay/'tools/tenda-hg1/mips_test_runtime.c', '-o', tmp/'mips'], check=True)
        subprocess.run(['qemu-mips', '-cpu', '4Kc', tmp/'mips'], check=True)
    # Exercise the real seq-file show function, including both error exits.
    driver = (here / 'hg1_r22_cam_observe.c').read_text()
    show = driver[driver.index('static int hg1_cam_show'):driver.index('static int __init')]
    (tmp / 'proc.c').write_text(r'''#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#define main binding_fixture
#include "cam_observer_test.c"
#undef main
#define seq_file _IO_FILE
#define GFP_KERNEL 0
#define seq_printf fprintf
#define seq_puts(s,text) fputs(text,s)
static unsigned allocs, frees;
static bool no_memory;
static void *kmalloc(size_t bytes, int flags) {
    (void)flags;
    if (no_memory) return NULL;
    allocs++; return malloc(bytes);
}
static void kfree(void *p) { frees++; free(p); }
static u64 instance = 1;
''' + show + r'''
int main(void) {
    no_memory=true; assert(hg1_cam_show(stdout,NULL)==-ENOMEM && !allocs);
    no_memory=false; assert(hg1_cam_show(stdout,NULL)==-EAGAIN && allocs==frees);
    luna_rx_binding_set(5,500,true);
    assert(!hg1_cam_show(stdout,NULL) && allocs==frees);
    return 0;
}
''')
    subprocess.run(['cc', '-Wall', '-Werror', '-O2', f'-I{tmp}', f'-I{chip}', f'-I{here}',
                    tmp / 'proc.c', '-o', tmp / 'proc'], check=True)
    record = json.loads(subprocess.check_output([tmp / 'proc'], text=True))
    assert record == dict(schema=1, observer_instance='0000000000000001',
                          cam_epoch='0000000000000001', positive_bindings=[
                              dict(flow=5, gem=500, version='0000000000000001')])
print('Sealed r22 CAM publication and companion reader passed.')
