#!/usr/bin/env python3
"""Exercise actual Luna PIO/MTD-read functions with bounded fake MMIO and clock."""
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
SOURCE=ROOT/'target/linux/realtek-luna/files-6.18/drivers/mtd/devices/luna_nor.c'
PRELUDE=r'''
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <assert.h>
#include <stdio.h>
typedef uint32_t u32;typedef uint8_t u8;typedef int64_t s64;typedef uint64_t u64;
typedef int64_t loff_t;typedef unsigned char u_char;
#define __iomem
#define BIT(n) (1U<<(n))
#define GENMASK(h,l) (((~0U)<<(l))&((~0U)>>(31-(h))))
#define FIELD_PREP(mask,v) ((v)<<__builtin_ctz(mask))
#define NSEC_PER_USEC 1000ULL
#define NSEC_PER_MSEC 1000000ULL
struct mtd_info { void *priv; u64 size; };
struct luna_nor {void *regs,*window;bool transport_fault;u64 transaction_deadline,operation_deadline;
 u64 transaction_end_ns,transaction_sample_ns,status1_observed_ns;bool status1_valid;u8 status1;int lock;
 int transfer_error;u8 transfer_opcode,transfer_phase;};
static u32 control,data[300];static unsigned data_n,reads,writes,mapped,entered,left,irq_depth,fail_at,ops;
static bool stuck;static u64 clock_ns,sleep_jump,irq_restore_jump;static u8 reply_byte;
static u64 ktime_get_ns(void){clock_ns+=10000;return clock_ns;}
static void tick(void){if(++ops==fail_at)stuck=true;}
static u32 readl(void *p){tick();reads++;if((uintptr_t)p==8)return stuck?0:control|0x08000c10;return (u32)reply_byte<<24;}
static void writel(u32 v,void *p){tick();writes++;if((uintptr_t)p==8){control=(v&~0xc00U)|((v>>20)&0xc00U);}
 else {assert(data_n<300);data[data_n++]=v;}}
static void ndelay(unsigned n){}
static void usleep_range(unsigned a,unsigned b){clock_ns+=sleep_jump;}
static u32 luna_prediction_enter(void){entered++;return 0x1234;}
static void luna_prediction_leave(u32 value){assert(value==0x1234);left++;}
#define local_irq_save(flags) do{flags=irq_depth;irq_depth++;}while(0)
#define local_irq_restore(flags) do{irq_depth=flags;clock_ns+=irq_restore_jump;irq_restore_jump=0;}while(0)
#define readx_poll_timeout_atomic(fn,ctx,v,cond,delay,timeout) ({int e=-ETIMEDOUT;for(unsigned q=0;q<2100;q++){v=fn(ctx);if(cond){e=0;break;}}e;})
static void mutex_lock(int *m){assert(!*m);*m=1;}
static void mutex_unlock(int *m){assert(*m);*m=0;}
static void memcpy_fromio(void *d,const void *s,size_t n){mapped++;memcpy(d,s,n);}
'''
# The simulated actual-CS bits must follow the requested CS for the select poll.
PRELUDE=PRELUDE.replace('control|0x08000c10','control|0x08000010')
POST=r'''
static struct luna_nor make_nor(unsigned fault){
 control=0xc8000c10;data_n=reads=writes=mapped=entered=left=irq_depth=ops=0;
 stuck=false;clock_ns=sleep_jump=irq_restore_jump=0;reply_byte=0xa5;fail_at=fault;
 return (struct luna_nor){0};
}
int main(void){
 u8 result[32],out[32];memset(out,0x5a,sizeof(out));struct luna_nor nor=make_nor(0);
 assert(!nor_cmd_xfer(&nor,0x5a,0x123456,1,NULL,result,sizeof(result)));
 assert(data_n==3&&data[0]==0x5a000000&&data[1]==0x12345600&&data[2]==0);
 for(unsigned i=0;i<32;i++)assert(result[i]==0xa5);
 assert(entered==1&&left==1&&!irq_depth&&!nor.transport_fault);
 unsigned baseline=ops;
 for(unsigned i=1;i<=baseline;i++){
  nor=make_nor(i);int ret=nor_cmd_xfer(&nor,0x5a,0x123456,1,NULL,result,sizeof(result));
  assert(ret==-ETIMEDOUT&&left==1&&entered==1&&!irq_depth&&nor.transport_fault);
  unsigned before=ops;assert(nor_cmd(&nor,0x05,-1,NULL,result,1)==-EIO&&before==ops);
  assert(clock_ns<100000000ULL);
 }
 nor=make_nor(0);assert(!nor_cmd(&nor,0x02,0x700000,out,NULL,sizeof(out)));
 assert(data_n==34&&data[0]==0x02000000&&data[1]==0x70000000);
 for(unsigned i=2;i<data_n;i++)assert(data[i]==0x5a000000);
 struct mtd_info mtd={&nor,sizeof(out)};size_t count=99;nor.window=out;
 assert(!luna_nor_read(&mtd,0,sizeof(out),&count,result)&&count==sizeof(out)&&mapped==1);
 nor.transport_fault=true;assert(luna_nor_read(&mtd,0,1,&count,result)==-EIO&&!count&&mapped==1);
 assert(luna_nor_read(&mtd,-1,1,&count,result)==-EINVAL&&!count&&mapped==1);
 assert(luna_nor_read(&mtd,sizeof(out),1,&count,result)==-EINVAL&&!count&&mapped==1);
 nor=make_nor(0);nor.operation_deadline=1;reply_byte=0;
 assert(!hg1_transfer(&nor,0x05,0,0,0,NULL,result,1));
 assert(nor.status1_valid&&!nor.status1&&nor.status1_observed_ns>nor.operation_deadline);
 assert(!hg1_transfer(&nor,0x03,3,0,0,NULL,result,1)); /* mandatory late readback */
 nor=make_nor(0);nor.operation_deadline=100000000ULL;sleep_jump=200000000ULL;reply_byte=1;
 assert(!hg1_transfer(&nor,0x05,0,0,0,NULL,result,1));
 assert(!nor.transfer_error&&nor.status1_observed_ns<nor.operation_deadline&&clock_ns>nor.operation_deadline);
 reply_byte=0;assert(!hg1_transfer(&nor,0x05,0,0,0,NULL,result,1));
 assert(!nor.status1&&!nor.transfer_error);
 nor=make_nor(0);nor.operation_deadline=100000000ULL;irq_restore_jump=200000000ULL;reply_byte=1;
 assert(!hg1_transfer(&nor,0x05,0,0,0,NULL,result,1));
 assert(nor.status1_observed_ns<nor.operation_deadline&&clock_ns>nor.operation_deadline);
 reply_byte=0;assert(!hg1_transfer(&nor,0x05,0,0,0,NULL,result,1));
 nor=make_nor(0);nor.operation_deadline=1;reply_byte=1;
 assert(hg1_transfer(&nor,0x05,0,0,0,NULL,result,1)==-ETIMEDOUT);
 assert(nor.transfer_error==-ETIMEDOUT&&nor.transfer_phase==LUNA_NOR_TRANSFER_BUSY_DEADLINE);
 assert(nor.status1_valid&&nor.status1==1&&nor.status1_observed_ns>=nor.operation_deadline&&!nor.transport_fault);
 nor=make_nor(1);nor.operation_deadline=100000000ULL;
 assert(hg1_transfer(&nor,0x03,3,0,0,NULL,result,1)==-ETIMEDOUT);
 assert(nor.transfer_phase==LUNA_NOR_TRANSFER_COMMAND&&nor.transport_fault);
 nor=make_nor(0);nor.operation_deadline=100000000ULL;
 assert(!hg1_transfer(&nor,0x03,3,0,0,NULL,result,1)&&!nor.transfer_error);
 nor=make_nor(0);nor.operation_deadline=1;irq_restore_jump=200000000ULL;
 assert(!hg1_transfer(&nor,OP_PP,3,0,0x700000,out,NULL,sizeof(out)));
 assert(nor.operation_deadline==nor.transaction_end_ns+100*NSEC_PER_MSEC);
 assert(clock_ns>nor.operation_deadline); /* arm from release, not delayed callback */
 nor=make_nor(0);nor.operation_deadline=1;
 assert(!hg1_transfer(&nor,OP_SE_4K,3,0,0x700000,NULL,NULL,0));
 assert(nor.operation_deadline==nor.transaction_end_ns+3000ULL*NSEC_PER_MSEC);
 u64 first_sector_deadline=nor.operation_deadline;clock_ns=first_sector_deadline+100000000ULL;
 assert(!hg1_transfer(&nor,OP_SE_4K,3,0,0x701000,NULL,NULL,0));
 assert(nor.operation_deadline==nor.transaction_end_ns+3000ULL*NSEC_PER_MSEC&&nor.operation_deadline>first_sector_deadline);
 nor=make_nor(0);nor.operation_deadline=3000000000ULL;clock_ns=2900000000ULL;reply_byte=1;
 assert(!hg1_transfer(&nor,OP_RDSR,0,0,0,NULL,result,1));
 clock_ns=3100000000ULL;reply_byte=0;assert(!hg1_transfer(&nor,OP_RDSR,0,0,0,NULL,result,1));
 nor=make_nor(0);nor.operation_deadline=3000000000ULL;clock_ns=3100000000ULL;reply_byte=1;
 assert(hg1_transfer(&nor,OP_RDSR,0,0,0,NULL,result,1)==-ETIMEDOUT);
 assert(nor.transfer_phase==LUNA_NOR_TRANSFER_BUSY_DEADLINE);
 puts("PASS: actual PIO byte order and bounded failures, fresh ready after sleep/IRQ-restore delay, true busy timeout, command-release deadline arms, late readback and faulted aperture refusal. Simulated MMIO.");
 return 0;
}
'''
class NorTransportTests(unittest.TestCase):
 def test_actual_transport(self):
  source=SOURCE.read_text()
  constants=source[source.index('#define SFCSR'):source.index('struct luna_nor_program_fault {')]
  funcs=source[source.index('static u32 sfcsr_read'):source.index('static int hg1_error')]
  read=source[source.index('static int luna_nor_read'):source.index('/* Preserve the first failure in RAM.')]
  with tempfile.TemporaryDirectory(prefix='hg1-nor-transport-') as name:
   p=Path(name);(p/'test.c').write_text(PRELUDE+constants+funcs+read+POST)
   subprocess.run(['cc','-O1','-g','-no-pie','-fsanitize=address,undefined',str(p/'test.c'),'-o',str(p/'test')],check=True)
   subprocess.run([str(p/'test')],check=True,timeout=30)
if __name__=='__main__':unittest.main()
