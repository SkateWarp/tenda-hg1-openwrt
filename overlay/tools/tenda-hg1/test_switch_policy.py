#!/usr/bin/env python3
"""Execute the actual driver mode transition against bounded MMIO fault models."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
DRIVER = ROOT/'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/rtl9602c_eth.c'
PREFIX = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
typedef uint32_t u32;
#define BIT(n) (1u << (n))
static u32 ram[0x30000/4];
static unsigned writes, ignore_write, flush_ports;
static bool stuck_flush, hg1_vlan_passthrough;
typedef uint16_t u16;
struct switch_map { unsigned pon_port, cpu_port; };
static const struct switch_map map={2,3};
struct rtl9602c_eth { void *sw; u32 hg1_l2_saved[9]; bool hg1_l2_saved_valid; const struct switch_map *swm; };
static int fail_vid=-1;
static unsigned vlan_calls, last_vid;
static int rtl9602c_vlan_write(struct rtl9602c_eth *ep, u16 vid, u32 mbr, u32 untag, u32 ext) {
 (void)ep; assert(mbr==(hg1_vlan_passthrough?15:12));assert(untag==0 && ext==1);
 vlan_calls++;last_vid=vid;return vid==fail_vid?-ETIMEDOUT:0;
}
static u32 ioread32(void *p) { return *(u32 *)p; }
static void iowrite32(u32 value, void *p) {
 unsigned off=(char *)p-(char *)ram;
 writes++;
 if(writes==ignore_write)return;
 *(u32 *)p=value;
 if(off==0x17028) {
  flush_ports|=value&15; *(u32 *)p &= ~15u;
  if(stuck_flush)ram[0x17024/4]|=1;
 }
}
#define readl_poll_timeout_atomic(p,value,condition,delay,timeout) ({ \
 int rc=-ETIMEDOUT; assert((timeout)==20000); \
 for(unsigned tries=0;tries<3;tries++){value=ioread32(p);if(condition){rc=0;break;}} rc; })
'''
SUFFIX = r'''
static struct rtl9602c_eth reset(void) {
 for(unsigned i=0;i<sizeof(ram)/sizeof(*ram);i++)ram[i]=0xa5ffffff;
 ram[0x17024/4]=0xa5001230;
 writes=ignore_write=flush_ports=0;stuck_flush=false;hg1_vlan_passthrough=true;
 return (struct rtl9602c_eth){.sw=ram,.swm=&map};
}
int main(void) {
 struct rtl9602c_eth ep=reset();
 assert(rtl9602c_wan_vids_admit(&ep)==0 && vlan_calls==4096 && last_vid==4095);
 fail_vid=0;vlan_calls=0;
 assert(rtl9602c_wan_vids_admit(&ep)==1 && vlan_calls==1);
 fail_vid=4095;vlan_calls=0;
 assert(rtl9602c_wan_vids_admit(&ep)==4096 && vlan_calls==4096);
 fail_vid=-1;vlan_calls=0;hg1_vlan_passthrough=false;
 assert(rtl9602c_wan_vids_admit(&ep)==0 && vlan_calls==4094 && last_vid==4094);
 hg1_vlan_passthrough=true;
 const u32 reg[]={0x17008,0x1700c,0x1c00c,0x1c004,0x1c000,0x1c008,0x17020,0x17024,0x17000};
 u32 before[9];for(unsigned i=0;i<9;i++)before[i]=ram[reg[i]/4];
 assert(rtl9602c_hg1_learning(&ep)==0);
 assert(flush_ports==15);
 assert((ram[0x17008/4]&0x3fffff)==0 && (ram[0x1700c/4]&0x3fffff)==0);
 assert((ram[0x1c008/4]&0xff)==0x2a);
 assert(!(ram[0x17000/4]&BIT(22)));
 assert(ram[0x17024/4]==before[7]);
 assert(ep.hg1_l2_saved_valid);
 /* Reopening in the same mode must not replace the saved router policy. */
 assert(rtl9602c_hg1_learning(&ep)==0);
 hg1_vlan_passthrough=false;
 assert(rtl9602c_hg1_learning(&ep)==0);
 assert(!ep.hg1_l2_saved_valid);
 for(unsigned i=0;i<9;i++)assert(ram[reg[i]/4]==before[i]);
 /* Every controlled write, including restoring flush selectors, is read back.
  * Flush trigger completion is modeled separately, not treated as readback proof. */
 for(unsigned fail=1;fail<=14;fail++) {
  if(fail>=10 && fail<=13)continue;
  ep=reset();ignore_write=fail;
  assert(rtl9602c_hg1_learning(&ep)==-EIO);
  hg1_vlan_passthrough=false;ignore_write=0;
  assert(rtl9602c_hg1_learning(&ep)==0);
  for(unsigned i=0;i<9;i++)assert(ram[reg[i]/4]==before[i]);
 }
 ep=reset();ram[0x17024/4]|=1;
 assert(rtl9602c_hg1_learning(&ep)==-ETIMEDOUT && flush_ports==0);
 ep=reset();stuck_flush=true;
 assert(rtl9602c_hg1_learning(&ep)==-ETIMEDOUT && flush_ports==1);
 puts("PASS: actual HG1 switch transition, learning, flush selection, readbacks, timeouts and restoration; simulated MMIO");
}
'''

class SwitchPolicy(unittest.TestCase):
    def test_actual_transition_with_faults(self):
        source=DRIVER.read_text()
        body=source.split('static int hg1_sw_update(',1)[1].split('static int rtl9602c_sw_min_init(',1)[0]
        body='static int hg1_sw_update('+body
        vlan=source.split('static int rtl9602c_wan_vids_admit(',1)[1].split('/* Both Linux devices',1)[0]
        body='static int rtl9602c_wan_vids_admit('+vlan+body
        with tempfile.TemporaryDirectory(prefix='hg1-switch-') as name:
            temp=Path(name);c=temp/'test.c';exe=temp/'test'
            c.write_text(PREFIX+body+SUFFIX)
            subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-no-pie',
                            '-fsanitize=address,undefined',str(c),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=30)

if __name__=='__main__':unittest.main(verbosity=2)
