/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Production decoder and sampler with a read-only register boundary.
 * This is not a model of downstream hardware completion or packet flow. */
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <errno.h>
typedef uint32_t u32;
#define READ_ONCE(x) (x)
#define CHECK(x) do { checks++; assert(x); } while (0)
#define PI_PONIP_CTL_DS 0xa0ac
#define PI_PON_DSC_USAGE_DS 0xa0bc
#define PI_PON_IPSTS_DS 0xa0c0
#define PI_PON_DS_PBO_PAGE_Q0 0xa100
static bool luna_hg1, luna_driver_ready, luna_activation_ready, luna_stopping;
static bool luna_nic_reset_pending;
static unsigned checks, cases, reads, writes, usage_reads, bosa_depth, fsm_depth;
static u32 control, status, usage[2], queues[3];
static u32 pi_rd(u32 offset)
{
    CHECK(bosa_depth==1 && fsm_depth==1);reads++;
    if(offset==PI_PONIP_CTL_DS)return control;
    if(offset==PI_PON_IPSTS_DS)return status;
    if(offset==PI_PON_DSC_USAGE_DS) {
        CHECK(usage_reads<2);return usage[usage_reads++];
    }
    CHECK(offset>=PI_PON_DS_PBO_PAGE_Q0 && offset<=PI_PON_DS_PBO_PAGE_Q0+8 && !(offset&3));
    return queues[(offset-PI_PON_DS_PBO_PAGE_Q0)/4];
}
static void __attribute__((unused)) pi_wr(u32 offset,u32 value)
{ (void)offset;(void)value;writes++; }
#include "luna_ds_observe.inc"
#ifndef __mips__
static int bosa_lock,luna_fsm_lock;
#define mutex_lock(p) do {(void)(p);CHECK(!bosa_depth++ && !fsm_depth);} while(0)
#define mutex_unlock(p) do {(void)(p);CHECK(bosa_depth--==1 && !fsm_depth);} while(0)
#define spin_lock_bh(p) do {(void)(p);CHECK(bosa_depth==1 && !fsm_depth++);} while(0)
#define spin_unlock_bh(p) do {(void)(p);CHECK(fsm_depth--==1 && bosa_depth==1);} while(0)
struct seq_file {char text[2048];unsigned used;};
static void seq_printf(struct seq_file *s,const char *format,...) __attribute__((format(printf,2,3)));
static void seq_printf(struct seq_file *s,const char *format,...)
{
    CHECK(bosa_depth==1 && !fsm_depth);
    va_list ap;va_start(ap,format);
    int n=vsnprintf(s->text+s->used,sizeof(s->text)-s->used,format,ap);va_end(ap);
    CHECK(n>=0 && (unsigned)n<sizeof(s->text)-s->used);s->used+=n;
}
static void seq_puts(struct seq_file *s,const char *text) {seq_printf(s,"%s",text);}
#include "ds_proc.inc"
#endif
static void reset(void)
{
    cases++;reads=writes=usage_reads=bosa_depth=fsm_depth=0;
    control=status=usage[0]=usage[1]=0;memset(queues,0,sizeof(queues));
    luna_hg1=luna_driver_ready=luna_activation_ready=true;
    luna_stopping=luna_nic_reset_pending=false;
}
static void fields(void)
{
    for(unsigned n=0;n<8192;n++) {
        reset();
        control=0xfedcba98u|(n&1);status=0xa5a5a5a4u|((n>>1)&1);
        usage[0]=n|((n^8191)<<16)|((n&1)<<31)|0x6000e000;
        usage[1]=(n^0x1555)|(((n+17)&8191)<<16)|((u32)(!(n&1))<<31)|0x6000e000;
        for(unsigned q=0;q<3;q++)
            queues[q]=((n+q*257)&8191)|(((n^(q*1139))&8191)<<13)|0xfc000000;
        struct luna_ds_register_sample out;
        memset(&out,0xa5,sizeof(out));bosa_depth=fsm_depth=1;
        CHECK(luna_ds_sample_registers(&out));bosa_depth=fsm_depth=0;
        CHECK(reads==7 && usage_reads==2 && !writes);
        CHECK(out.buffer_enabled==(n&1) && out.init_ready==((n>>1)&1));
        CHECK(out.before.sram_pages==n && out.before.dram_pages==(n^8191));
        CHECK(out.before.descriptor_valid==(n&1));
        CHECK(out.after.sram_pages==(n^0x1555) && out.after.dram_pages==((n+17)&8191));
        CHECK(out.after.descriptor_valid==!(n&1));
        for(unsigned q=0;q<3;q++) {
            CHECK(out.queue_current[q]==((n+q*257)&8191));
            CHECK(out.queue_peak[q]==((n^(q*1139))&8191));
        }
        CHECK(luna_hg1 && luna_driver_ready && luna_activation_ready && !luna_stopping && !luna_nic_reset_pending);
    }
}
static void availability(void)
{
    for(unsigned bits=0;bits<32;bits++) {
        reset();luna_hg1=bits&1;luna_driver_ready=bits&2;luna_activation_ready=bits&4;
        luna_stopping=bits&8;luna_nic_reset_pending=bits&16;
        struct luna_ds_register_sample out,before;
        memset(&out,0xa5,sizeof(out));before=out;bosa_depth=fsm_depth=1;
        bool ok=luna_ds_sample_registers(&out);bosa_depth=fsm_depth=0;
        CHECK(ok==(bits==7));
        if(!ok)CHECK(!reads && !writes && !memcmp(&out,&before,sizeof(out)));
        else CHECK(reads==7 && !writes);
    }
    reset();CHECK(!luna_ds_sample_registers(NULL) && !reads && !writes);
}
#ifndef __mips__
static void renderer(void)
{
    reset();struct seq_file out={0};
    control=status=1;usage[0]=0x9fff1fff;usage[1]=0x00110012;
    queues[0]=1|(2<<13);queues[1]=3|(4<<13);queues[2]=5|(6<<13);
    CHECK(!luna_ds_proc_show(&out,NULL));
    CHECK(reads==7 && !writes && !bosa_depth && !fsm_depth);
    CHECK(strstr(out.text,"scope: global observations; not per-flow retirement evidence"));
    CHECK(strstr(out.text,"available: 1\n"));
    CHECK(strstr(out.text,"before: sram_pages=8191 dram_pages=8191 descriptor_valid_flag=1\n"));
    CHECK(strstr(out.text,"after: sram_pages=18 dram_pages=17 descriptor_valid_flag=0\n"));
    CHECK(strstr(out.text,"queue0: current_pages=1 peak_pages=2\n"));
    CHECK(strstr(out.text,"queue1: current_pages=3 peak_pages=4\n"));
    CHECK(strstr(out.text,"queue2: current_pages=5 peak_pages=6\n"));
    CHECK(!strstr(out.text,"queue3") && !strstr(out.text,"drained=") && !strstr(out.text,"key="));
    reset();memset(&out,0,sizeof(out));luna_nic_reset_pending=true;
    CHECK(!luna_ds_proc_show(&out,NULL));
    CHECK(strstr(out.text,"available: 0\n") && !strstr(out.text,"sram_pages="));
    CHECK(!reads && !writes && !bosa_depth && !fsm_depth);
    reset();memset(&out,0,sizeof(out));luna_stopping=true;
    CHECK(luna_ds_proc_show(&out,NULL)==-ESHUTDOWN);
    CHECK(!out.used && !reads && !writes && !bosa_depth && !fsm_depth);
}
#endif
static void number(unsigned n)
{
    char b[16];unsigned p=sizeof(b)-1;b[p]=0;
    do {b[--p]='0'+n%10;n/=10;}while(n);
    puts(b+p);
}
int main(void)
{
    fields();availability();
#ifndef __mips__
    renderer();
#endif
    puts("Downstream observation: PASS; assertions / scenarios:");number(checks);number(cases);
    return 0;
}
