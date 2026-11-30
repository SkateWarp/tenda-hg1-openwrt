#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
'''Run the actual reader and proc formatter on register fixtures.'''
from pathlib import Path
import argparse
import subprocess
import tempfile
source = Path(__file__).with_name('hg1_ale_observe.c').read_text()
defs = source[source.index('#define HG1_CAPTURE_BASE'):source.index('static void __iomem')]
functions = source[source.index('struct capture_view {'):source.index('static int __init')]
stub = '''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
#define BIT(n) (1u<<(n))
#define GENMASK(h,l) ((~0u<<(l)) & (~0u>>(31-(h))))
static u32 reg[0x17c/4];
static unsigned char *capture=(unsigned char *)reg;
static unsigned reads, change = ~0u, change_offset, change_bit;
static const unsigned offsets[] = {0,0x40,0xa8,0xac,0x16c,0x170,0x158,0};
static u32 ioread32(void *p)
{
    assert((unsigned char *)p - capture == offsets[reads % 8]);
    if (++reads == change)
        reg[change_offset/4] ^= 1u << change_bit;
    return *(u32 *)p;
}
struct seq_file {char out[256];size_t used;};
#ifdef FREESTANDING_TEST
/* The target musl uses Lexra-specific TLS. Only literals and %u occur here. */
static char *find_text(const char *haystack, const char *needle)
{
    size_t n = strlen(needle);
    while (*haystack && strncmp(haystack, needle, n))
        haystack++;
    return *haystack || !n ? (char *)haystack : NULL;
}
#define strstr find_text
static void seq_printf(struct seq_file *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    while (*fmt) {
        if (*fmt != '%') {
            assert(s->used + 1 < sizeof(s->out));
            s->out[s->used++] = *fmt++;
            continue;
        }
        assert(fmt[1] == 'u');
        fmt += 2;
        unsigned v = va_arg(ap, unsigned), n = 0;
        char digits[10];
        do {
            digits[n++] = '0' + v % 10;
            v /= 10;
        } while (v);
        assert(s->used + n < sizeof(s->out));
        while (n)
            s->out[s->used++] = digits[--n];
    }
    va_end(ap);
    s->out[s->used] = 0;
}
#else
static void seq_printf(struct seq_file *s,const char *fmt,...)
{
    va_list ap;
    va_start(ap,fmt);
    s->used+=vsnprintf(s->out+s->used,sizeof(s->out)-s->used,fmt,ap);
    va_end(ap);
}
#endif
static void seq_putc(struct seq_file *s,int c) {s->out[s->used++]=c;s->out[s->used]=0;}
'''
main = '''
int main(void)
{
    struct seq_file f={0};
    reg[0x000/4]=1u<<21;
    /* Literal physical positions from the RTL9602C field layout. */
    reg[0x040/4]=153u | (127u<<14) | (1u<<21);
    reg[0x0a8/4]=1u<<31;
    reg[0x0ac/4]=1u;
    reg[0x16c/4]=157u<<18;
    reg[0x170/4]=3u | (255u<<4) | (255u<<19) | (1u<<12) | (1u<<27);
    reg[0x158/4]=(1u<<14) | (1u<<13) | (1u<<15);
    capture_show(&f,NULL);
    assert(strstr(f.out,"stable=1 valid=1 source=0 command=0 mode=0"));
    assert(strstr(f.out,"input_port=3 input_len=153 result_port=3 result_len=157"));
    assert(strstr(f.out,"input_pon_index=127 result_port_mask=255 result_reason=255 result_l34_translation=1"));
    assert(reads==16);
    /* A control change during either sample suppresses both headers. */
    f=(struct seq_file){0}; change=reads+8; change_offset=0; change_bit=21;
    capture_show(&f,NULL);
    assert(strstr(f.out,"stable=0") && !strstr(f.out,"input_len"));
    reg[0]=1u<<21 | 2u; f=(struct seq_file){0}; change=0;
    capture_show(&f,NULL);
    assert(strstr(f.out,"source=1") && !strstr(f.out,"input_len"));
    /* Unrelated bits in the same words must not leak into displayed fields. */
    reg[0]=1u<<21; reg[0x40/4]=64u | (1u<<21);
    reg[0x170/4]=(1u<<18) | (1u<<27); reg[0x158/4]=(1u<<13)|(1u<<15);
    f=(struct seq_file){0}; capture_show(&f,NULL);
    assert(strstr(f.out,"input_pon_index=0 result_port_mask=0 result_reason=0 result_l34_translation=0"));
    /* Same port/length, but a service or decision changes between observations. */
    const unsigned fields[][2]={{0x40,14},{0x170,4},{0x170,19},{0x158,14}};
    for (unsigned i=0;i<sizeof(fields)/sizeof(fields[0]);i++) {
        change_offset=fields[i][0]; change_bit=fields[i][1]; change=reads+9;
        f=(struct seq_file){0}; capture_show(&f,NULL);
        assert(strstr(f.out,"stable=0") && !strstr(f.out,"input_port"));
    }
    change=0; reg[0]=(1u<<21) | (1u<<2); f=(struct seq_file){0}; capture_show(&f,NULL);
    assert(strstr(f.out,"input_len=") && !strstr(f.out,"input_pon_index="));
    reg[0]=0; f=(struct seq_file){0}; capture_show(&f,NULL);
    assert(!strstr(f.out,"input_len=") && !strstr(f.out,"input_pon_index="));
    reg[0]=(1u<<21)|1u; f=(struct seq_file){0}; capture_show(&f,NULL);
    assert(!strstr(f.out,"input_len="));
    puts("switch capture fields, eligibility and changes between reads passed");
}
'''
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--mips-cc', help='Build a static big-endian MIPS executable for qemu-mips')
args = parser.parse_args()
with tempfile.TemporaryDirectory() as d:
    code=Path(d)/'fixture.c'; out=Path(d)/'test'
    code.write_text(defs+stub+functions+main)
    runtime = Path(__file__).resolve().parents[2] / 'overlay/tools/tenda-hg1/mips_test_runtime.c'
    compiler = ([args.mips_cc, '-static','-nostdlib','-DFREESTANDING_TEST','-EB','-march=mips32',
                 '-G0','-mno-abicalls','-fno-pic','-fno-stack-protector','-fno-builtin',
                 '-msoft-float','-Wl,-e,_start',str(runtime)] if args.mips_cc else
                ['cc','-fsanitize=undefined','-fno-sanitize-recover=all'])
    subprocess.run(compiler + ['-Wall','-Werror','-O2',str(code),'-o',str(out)],check=True)
    run = ['qemu-mips','-cpu','4Kc'] if args.mips_cc else []
    subprocess.run(run + [str(out)],check=True)
