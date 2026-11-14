/* SPDX-License-Identifier: GPL-2.0-only */
/* Execute the actual kernel owner with a synthetic optical bus, firmware,
 * GPIOs, clock, and GPON boundary. This is not an ASIC or electrical model. */
#include "hg1_optics_sequence.h"
#include "hg1_optics_replay.c"
#include <stdarg.h>
#include <stdio.h>
#include <assert.h>
#define CONFIG_LUNA_HG1_OPTICS 1
#define lockdep_assert_held(x) ((void)(x))
#define mutex_lock(x) ((void)(x))
#define mutex_unlock(x) ((void)(x))
#define READ_ONCE(x) (x)
#define time_after(a,b) ((long)((b)-(a)) < 0)
#define time_after_eq(a,b) ((long)((a)-(b)) >= 0)
#define msecs_to_jiffies(x) ((unsigned long)(x))
#define jiffies_to_msecs(x) ((unsigned)(x))
#define pr_err(...) ((void)0)
#define pr_info(...) ((void)0)
#define SOC_IO_GPIO_EN 10
#define SOC_IO_MODE_EN 11
#define GPON_GTC_US_CFG 12
#define GPON_GTC_US_PROC_MODE 13
#define GPON_US_CFG_BEN_POLAR 8
#define PI_PONIP_CTL_US 14
#define module_param_cb(...)
#define MODULE_PARM_DESC(...)
#define GPON_BWMAP_CTRL 0x200c
#define GPON_OPTIC_VCC 1
#define GPON_OPTIC_RX 2
#define GPON_OPTIC_TX 4
#define GPON_OPTIC_BIAS 8
#define GPON_OPTIC_TEMP 16
struct proc_dir_entry { int unused; };
struct kernel_param { int unused; };
struct kernel_param_ops { int (*set)(const char *,const struct kernel_param *); };
struct seq_file { char text[2048]; unsigned used; };
struct firmware { size_t size; const u8 *data; };
struct gpon_optic_reading { unsigned have,vcc_100uv,bias_2ua; int temp_256,tx_cdbm,rx_cdbm; };
static struct memory_bus bus;
static bool luna_activation_ready;
static unsigned fake_select, fake_mode, fake_us, fake_process, fake_gate;
static int fake_pdir, fake_ddir;
static unsigned probe_calls, io_fault_at, guard_fault_at, guard_fault_kind;
static void test_before(void);
static void test_after(void);
static unsigned long jiffies, luna_optic_last_at;
static u8 file_data[1566];
static struct firmware fw={sizeof(file_data),file_data};
static struct gpon_optic_reading luna_optic_last;
static int bosa_lock, gpon_fsm_state, bosa_laser_up;
static int luna_optical_init_error,bosa_cal_error;
static int laser_tx_pwr=1,laser_tx_dis=2;
static int power_level,disable_level,activation_calls,activate_error,gpio_error,firmware_error;
static bool luna_hg1,luna_driver_ready,luna_stopping,luna_hg1_rx_staged,luna_hg1_identity_staged;
static bool luna_hg1_optics_ready,gpon_hold,laser_off,skip_bosa;
static struct { bool hold; } luna_ploam_cfg_live;
static unsigned capture[66],capture_writes,omci_publications;
static u64 ktime_get_ns(void) { return bus.elapsed*1000; }
static void usleep_range(unsigned low,unsigned high) { bus.elapsed+=high; jiffies=(unsigned long)(bus.elapsed/1000); }
static int bosa_read_reg(unsigned reg) { u8 v; test_before(); int r=memory_read(&bus,reg,&v); test_after(); return r?r:v; }
static int bosa_write_reg(unsigned reg,u8 value) { test_before(); int r=memory_write(&bus,reg,value); test_after(); return r; }
static int luna_gpio_drive(int pin,bool level,const char *what) {
 if(gpio_error) return -EIO;
 if(pin==laser_tx_pwr) power_level=level; else disable_level=level;
 return 0;
}
static int luna_quiesce_begin_locked(void) { luna_activation_ready=false; disable_level=1; return gpio_error?-EIO:0; }
static int luna_quiesce_finish_locked(int error) { return error; }
static int luna_quiesce_locked(void) { return luna_quiesce_finish_locked(luna_quiesce_begin_locked()); }
static int luna_activate_locked(bool changed) {
 activation_calls++;
 assert(luna_hg1_optics_ready && bosa_laser_up && !gpon_hold && !laser_off && !skip_bosa);
 if(activate_error) return -EIO;
 luna_activation_ready=true; disable_level=0; return 0;
}
static void luna_resume_poll(void) {}
static int request_firmware_direct(const struct firmware **out,const char *name,void *device) {
 if(firmware_error) return firmware_error;
 assert(!strcmp(name,"hg1-rtl8290b.bin")); *out=&fw; return 0;
}
static void release_firmware(const struct firmware *f) {}
static int gpiod_get_raw_value(int pin) {return pin==laser_tx_pwr?power_level:disable_level;}
static int gpiod_get_direction(int pin) {return pin==laser_tx_pwr?fake_pdir:fake_ddir;}
static unsigned sw_rd(unsigned reg) {assert(reg==SOC_IO_GPIO_EN||reg==SOC_IO_MODE_EN);return reg==SOC_IO_GPIO_EN?fake_select:fake_mode;}
static unsigned pi_rd(unsigned reg) {assert(reg==PI_PONIP_CTL_US);return fake_gate;}
static unsigned gpon_rd(unsigned reg) {
 if(reg==GPON_GTC_US_CFG) return fake_us;
 if(reg==GPON_GTC_US_PROC_MODE) return fake_process;
 return reg==0x2010?capture[0]:capture[2+(reg-0x2400)/4];
}
static void gpon_wr(unsigned reg,unsigned value) { assert(reg==0x200c); capture_writes++; }
static int gpon_ddm_uw10_to_cdbm(u32 value) { return value?100:0; }
static void rtl9602c_eth_omci_set_optical(int rx,int tx) { omci_publications++; }
static int sysfs_streq(const char *a,const char *b) { return !strncmp(a,b,strlen(b)) && (a[strlen(b)]=='\n'||!a[strlen(b)]); }
static void seq_printf(struct seq_file *s,const char *fmt,...) {
#ifndef HG1_RUNTIME_MIPS
 va_list ap;va_start(ap,fmt);int n=vsnprintf(s->text+s->used,sizeof(s->text)-s->used,fmt,ap);va_end(ap);
 assert(n>=0 && (unsigned)n<sizeof(s->text)-s->used);s->used+=n;
#endif
}
static void seq_putc(struct seq_file *s,char c) { seq_printf(s,"%c",c); }
static void seq_puts(struct seq_file *s,const char *str) { seq_printf(s,"%s",str); }
#include "luna_hg1_optics.inc"
static void reset(unsigned fail) {
 memset(&hg1_adc,0,sizeof(hg1_adc));
 fake_select=BIT(0)|BIT(13); fake_mode=0x01024040;
 fake_us=GPON_US_CFG_BEN_POLAR;fake_process=fake_gate=0;
 fake_pdir=fake_ddir=0;luna_activation_ready=false;bosa_laser_up=0;
 probe_calls=io_fault_at=guard_fault_at=guard_fault_kind=0;
 memset(&hg1_opt,0,sizeof(hg1_opt));memset(file_data,0,sizeof(file_data));
 memory_setup(&bus,fail,0);memset(capture,0,sizeof(capture));
 file_data[512]=133;file_data[264]=0x9c;file_data[265]=0x40;file_data[1440]=1;file_data[1356]=0x20;
 luna_hg1=luna_driver_ready=luna_hg1_rx_staged=luna_hg1_identity_staged=true;
 luna_stopping=luna_hg1_optics_ready=false;gpon_hold=laser_off=skip_bosa=true;
 gpon_fsm_state=1;power_level=disable_level=1;activation_calls=activate_error=gpio_error=firmware_error=0;
 jiffies=0;capture_writes=omci_publications=0;fw.size=sizeof(file_data);
}

static void test_before(void) {
 if(!hg1_adc.active) return;
 probe_calls++;
 if(probe_calls==io_fault_at) bus.fail_at=bus.calls+1;
}
static void test_after(void) {
 if(!hg1_adc.active || probe_calls!=guard_fault_at) return;
 switch(guard_fault_kind) {
 case 0: power_level=-1; break;
 case 1: disable_level=0; break;
 case 2: fake_pdir=1; break;
 case 3: fake_ddir=1; break;
 case 4: fake_select&=~BIT(0); break;
 case 5: fake_select&=~BIT(13); break;
 case 6: fake_mode^=BIT(19); break;
 case 7: fake_us=0; break;
 case 8: fake_process|=1; break;
 case 9: fake_gate|=1; break;
 case 10: gpon_hold=false; break;
 case 11: laser_off=false; break;
 case 12: skip_bosa=false; break;
 case 13: luna_hg1_optics_ready=true; break;
 case 14: luna_activation_ready=true; break;
 case 15: bosa_laser_up=1; break;
 default: assert(0);
 }
}
static void stopped(int err, unsigned expected_calls) {
 assert(!hg1_opt.running && hg1_opt.error==err && !luna_hg1_optics_ready);
 assert(!luna_activation_ready && !bosa_laser_up);
 assert(gpon_hold && laser_off && skip_bosa && power_level && disable_level);
 assert(probe_calls==expected_calls && !activation_calls);
 unsigned before=bus.calls;
 assert(hg1_optics_start_locked()==err && bus.calls==before);
}
int main(void) {
 unsigned faults=0,n;
 reset(0);assert(!hg1_optics_start_locked());n=probe_calls;
 assert(n>100 && hg1_adc.count<1024 && activation_calls==1);
 for(unsigned i=0;i<hg1_adc.count;i++) assert(hg1_adc.samples[i].closed && !hg1_adc.samples[i].rc);
 assert(hg1_opt.running && !hg1_adc.active);
 for(unsigned i=1;i<=n;i++) {
  reset(0);io_fault_at=i;assert(hg1_optics_start_locked()==-EIO);stopped(-EIO,i);faults++;
  for(unsigned k=0;k<16;k++) {
   reset(0);guard_fault_at=i;guard_fault_kind=k;
   assert(hg1_optics_start_locked()==-EPERM);stopped(-EPERM,i);faults++;
  }
 }
 reset(0);activate_error=1;assert(hg1_optics_start_locked()==-EIO);
 assert(activation_calls==1 && !hg1_opt.running && power_level && disable_level);
 assert(gpon_hold && laser_off && skip_bosa);
 reset(0);hg1_adc.active=true;hg1_adc.count=1024;hg1_opt.deadline=1000000000;
 unsigned before=bus.calls;
 assert(hg1_optics_write(0,0x212,0)==-ENOSPC && bus.calls==before);
 reset(0);hg1_adc.active=true;hg1_opt.deadline=0;
 assert(hg1_optics_write(0,0x212,0)==-ETIMEDOUT && !bus.calls);
 puts("ADC diagnostic: PASS; actual owner and sequence, simulated hardware boundaries; guard and I/O faults stop without retry; activation failure remains fatal.");
#ifndef HG1_RUNTIME_MIPS
 printf("TX transactions: %u; injected faults: %u\n",n,faults);
#endif
 return 0;
}
