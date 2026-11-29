#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
'''Run the actual reader and proc formatter on register fixtures.'''
from pathlib import Path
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
static u32 reg[0x17c/4];
static unsigned char *capture=(unsigned char *)reg;
static unsigned reads, change;
static u32 ioread32(void *p)
{
    if (++reads == change)
        reg[CTRL/4]^=1u<<21;
    return *(u32 *)p;
}
struct seq_file {char out[256];size_t used;};
static void seq_printf(struct seq_file *s,const char *fmt,...)
{
    va_list ap;
    va_start(ap,fmt);
    s->used+=vsnprintf(s->out+s->used,sizeof(s->out)-s->used,fmt,ap);
    va_end(ap);
}
static void seq_putc(struct seq_file *s,int c) {s->out[s->used++]=c;s->out[s->used]=0;}
'''
main = '''
int main(void)
{
    struct seq_file f={0};
    reg[0x000/4]=1u<<21;
    /* Literal physical positions from the RTL9602C field layout. */
    reg[0x040/4]=153u;
    reg[0x0a8/4]=1u<<31;
    reg[0x0ac/4]=1u;
    reg[0x16c/4]=157u<<18;
    reg[0x170/4]=3u;
    capture_show(&f,NULL);
    assert(strstr(f.out,"stable=1 valid=1 source=0 command=0 mode=0"));
    assert(strstr(f.out,"input_port=3 input_len=153 result_port=3 result_len=157"));
    assert(reads==14);
    /* A control change during either sample suppresses both headers. */
    f=(struct seq_file){0}; change=reads+7;
    capture_show(&f,NULL);
    assert(strstr(f.out,"stable=0") && !strstr(f.out,"input_len"));
    reg[0]=1u<<21 | 2u; f=(struct seq_file){0}; change=0;
    capture_show(&f,NULL);
    assert(strstr(f.out,"source=1") && !strstr(f.out,"input_len"));
    puts("read-only switch capture and unstable samples passed");
}
'''
with tempfile.TemporaryDirectory() as d:
    code=Path(d)/'fixture.c'; out=Path(d)/'test'
    code.write_text(defs+stub+functions+main)
    subprocess.run(['cc','-Wall','-Werror','-O2','-fsanitize=undefined','-fno-sanitize-recover=all',
                    str(code),'-o',str(out)],check=True)
    subprocess.run([str(out)],check=True)
