#!/usr/bin/env python3
"""Execute the actual driver mode transition against bounded MMIO fault models."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from test_tx_lifetime import function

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
static bool stuck_flush;
#define READ_ONCE(v) (v)
#include "hg1_test_mode.inc"
#include "hg1_datapath.h"
typedef uint16_t u16;
struct switch_map { unsigned pon_port, cpu_port, port_mask; };
static const struct switch_map map={2,3,15};
struct rtl9602c_eth { void *sw; u32 hg1_l2_saved[9]; bool hg1_l2_saved_valid, hg1_format_saved, pon_vlan_filter_ok; unsigned char hg1_tag_format[2]; const struct switch_map *swm; };
#define __iomem
#define IS_MODULE(c) 1
#define netdev_warn(...) do {} while (0)
#define rtl9602c_pon_notify(fn,value) assert((value) == !!pon_vid)
static int of_machine_is_compatible(const char *name) { return !strcmp(name, "tenda,hg1"); }
static unsigned int pon_vid=4025, port_vlans;
static u32 membership[4096], untagging[4096];
#include "hg1_switch_regs.inc"
static int fail_vid=-1;
static unsigned vlan_calls, last_vid;
static int rtl9602c_vlan_write(struct rtl9602c_eth *ep, u16 vid, u32 mbr, u32 untag, u32 ext) {
 (void)ep; assert(ext==1 || ext==7); membership[vid]=mbr; untagging[vid]=untag;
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
 writes=ignore_write=flush_ports=0;stuck_flush=false;hg1_mode=HG1_PASSTHROUGH;
 return (struct rtl9602c_eth){.sw=ram,.swm=&map};
}
int main(void) {
 struct rtl9602c_eth ep=reset();
 assert(rtl9602c_wan_vids_admit(&ep,hg1_mode)==0 && vlan_calls==4096 && last_vid==4095);
 fail_vid=0;vlan_calls=0;
 assert(rtl9602c_wan_vids_admit(&ep,hg1_mode)==1 && vlan_calls==1);
 fail_vid=4095;vlan_calls=0;
 assert(rtl9602c_wan_vids_admit(&ep,hg1_mode)==4096 && vlan_calls==4096);
 fail_vid=-1;vlan_calls=0;hg1_mode=HG1_MANAGED;
 assert(rtl9602c_wan_vids_admit(&ep,hg1_mode)==0 && vlan_calls==4094 && last_vid==4094);
 hg1_mode=HG1_MANUAL;vlan_calls=0;
 assert(hg1_raw_tags() && !hg1_vlan_passthrough());
 assert(!hg1_l34_ingress_isolated());
 assert(rtl9602c_wan_vids_admit(&ep,hg1_mode)==0 && vlan_calls==4096 && last_vid==4095);
 for(unsigned port=0; port<2; port++) {
  assert((hg1_isolation_mask(port,hg1_vlan_passthrough())&(1u<<2))==0);
  assert((hg1_isolation_mask(2,hg1_vlan_passthrough())&(1u<<port))==0);
 }
 hg1_mode=HG1_PASSTHROUGH;
 const u32 reg[]={0x17008,0x1700c,0x1c00c,0x1c004,0x1c000,0x1c008,0x17020,0x17024,0x17000};
 u32 before[9];for(unsigned i=0;i<9;i++)before[i]=ram[reg[i]/4];
 assert(rtl9602c_hg1_learning(&ep,hg1_vlan_passthrough())==0);
 assert(flush_ports==15);
 assert((ram[0x17008/4]&0x3fffff)==0 && (ram[0x1700c/4]&0x3fffff)==0);
 assert((ram[0x1c008/4]&0xff)==0x2a);
 assert(!(ram[0x17000/4]&BIT(22)));
 assert(ram[0x17024/4]==before[7]);
 assert(ep.hg1_l2_saved_valid);
 /* Reopening in the same mode must not replace the saved router policy. */
 assert(rtl9602c_hg1_learning(&ep,hg1_vlan_passthrough())==0);
 hg1_mode=HG1_MANAGED;
 assert(rtl9602c_hg1_learning(&ep,hg1_vlan_passthrough())==0);
 assert(!ep.hg1_l2_saved_valid);
 for(unsigned i=0;i<9;i++)assert(ram[reg[i]/4]==before[i]);
 /* Every controlled write, including restoring flush selectors, is read back.
  * Flush trigger completion is modeled separately, not treated as readback proof. */
 for(unsigned fail=1;fail<=14;fail++) {
  if(fail>=10 && fail<=13)continue;
  ep=reset();ignore_write=fail;
  assert(rtl9602c_hg1_learning(&ep,hg1_vlan_passthrough())==-EIO);
  hg1_mode=HG1_MANAGED;ignore_write=0;
  assert(rtl9602c_hg1_learning(&ep,hg1_vlan_passthrough())==0);
  for(unsigned i=0;i<9;i++)assert(ram[reg[i]/4]==before[i]);
 }
 ep=reset();ram[0x17024/4]|=1;
 assert(rtl9602c_hg1_learning(&ep,hg1_vlan_passthrough())==-ETIMEDOUT && flush_ports==0);
 ep=reset();stuck_flush=true;
 assert(rtl9602c_hg1_learning(&ep,hg1_vlan_passthrough())==-ETIMEDOUT && flush_ports==1);
 ep=reset();
 ram[0x2a010/4]=0x75;
 ram[0x2a014/4]=0x31;
 assert(!rtl9602c_sw_vlan_policy(&ep,HG1_MANUAL,true));
 for (unsigned i=0;i<4096;i++) assert(membership[i]==(i==SW_DEFAULT_VID?15u:12u) && !untagging[i]);
 assert((ram[0x27000/4]&0x3fffff)==(hg1_isolation_word(0,0,false)&0x3fffff));
 assert((ram[SW_VLAN_CTRL/4]&4) && ep.pon_vlan_filter_ok && ep.hg1_format_saved);
 assert(!rtl9602c_sw_vlan_policy(&ep,HG1_PASSTHROUGH,true));
 for (unsigned i=0;i<4096;i++) assert(membership[i]==15 && !untagging[i]);
 assert((ram[0x27000/4]&0x3fffff)==(hg1_isolation_word(0,0,true)&0x3fffff));
 assert(!rtl9602c_sw_vlan_policy(&ep,HG1_MANAGED,true));
 assert(!ep.hg1_format_saved && !ep.hg1_l2_saved_valid && !(ram[SW_VLAN_CTRL/4]&4));
 assert(ram[0x2a010/4]==0x75 && ram[0x2a014/4]==0x31);
 assert(membership[0]==12 && membership[4095]==12);
 for (unsigned mode=0;mode<=HG1_PASSTHROUGH;mode++) {
  fail_vid=100;
  assert(rtl9602c_sw_vlan_policy(&ep,mode,true)==-ETIMEDOUT);
  fail_vid=-1;
  assert(!rtl9602c_sw_vlan_policy(&ep,HG1_MANAGED,true));
 }
 puts("PASS: actual HG1 switch transition, learning, flush selection, readbacks, timeouts and restoration; simulated MMIO");
}
'''

class SwitchPolicy(unittest.TestCase):
    def test_mode_abi_and_retirement(self):
        source = DRIVER.read_text()
        mode = source[source.index('enum hg1_datapath_mode {'):
                      source.index('static int hg1_passthrough_get(')]
        names = ('hg1_passthrough_get', 'hg1_mode_get', 'hg1_l34_ingress_isolated_get',
                 'hg1_l34_ingress_isolated_set', 'hg1_change_mode',
                 'hg1_mode_set', 'hg1_passthrough_set')
        with tempfile.TemporaryDirectory(prefix='hg1-mode-') as directory:
            work = Path(directory)
            (work / 'hg1_kind.inc').write_text(mode)
            (work / 'hg1_mode_ops.inc').write_text( '\n'.join(function(source, n) for n in names))
            binary = work / 'mode'
            subprocess.run(['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                            '-Wno-unused-parameter', '-I' + directory, '-I' + str(DRIVER.parent),
                            str(Path(__file__).with_name('datapath_mode_test.c')), '-o', str(binary)],
                           check=True)
            subprocess.run([str(binary)], check=True, timeout=20)

    def test_actual_transition_with_faults(self):
        source=DRIVER.read_text()
        body='\n'.join(function(source,name) for name in (
            'rtl9602c_wan_vids_admit', 'hg1_sw_update', 'rtl9602c_hg1_learning', 'rtl9602c_sw_vlan_policy'))
        with tempfile.TemporaryDirectory(prefix='hg1-switch-') as name:
            temp=Path(name);c=temp/'test.c';exe=temp/'test'
            (temp/'hg1_test_mode.inc').write_text(source[source.index('enum hg1_datapath_mode {'):
                                                   source.index('static int hg1_passthrough_get(')])
            regs=(DRIVER.parent/'luna_eth_regs.h').read_text()
            constants=('SW_VLAN_PORT_ACCEPT_FRAME_TYPE','SW_VLAN_PB_VID_PORTS','SW_VLAN_PB_VID_BITS',
                       'SW_VLAN_PB_VID','SW_VLAN_EGRESS_TAG','SW_VLAN_INGRESS','SW_VLAN_CTRL',
                       'SW_DEFAULT_VID','SW_WAN_PVID','SW_PORT_VID_BASE','SW_VLAN_CTRL_VAL','SW_PACKED_PER_WORD')
            import re
            values=[re.search(r'^#define '+r'\s*'+n+r'(?=[\s(])[^\n]+', regs+'\n'+source,re.M).group().split('/*')[0]
                    for n in constants]
            values.extend(function(regs,n) for n in ('sw_packed_off','sw_packed_lsb','sw_packed_ins'))
            (temp/'hg1_switch_regs.inc').write_text('\n'.join(values))
            c.write_text(PREFIX+body+SUFFIX)
            subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-no-pie',
                            '-fsanitize=address,undefined','-I'+str(DRIVER.parent),str(c),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=30)

if __name__=='__main__':unittest.main(verbosity=2)
