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
#define pr_info(...) test_info(__VA_ARGS__)
#define SOC_IO_GPIO_EN 10
#define SOC_IO_MODE_EN 11
#define GPON_GTC_US_CFG 12
#define GPON_GTC_US_PROC_MODE 13
#define GPON_US_CFG_BEN_POLAR 8
#define PI_PONIP_CTL_US 14
#define module_param_cb(...)
#define module_param_named(...)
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
static int g0_result, g0_level_model, low_error, high_error;
static unsigned high_error_at, high_bad_at;
static bool low_bad, high_bad, late_low, entry_bad, gate_on_g0;
static unsigned low_writes, high_writes, g0_writes, micro_waits, probe_waits;
static unsigned wait_fault_at, wait_fault_kind, micro_fault_at, overflow_at;
static unsigned timeout_at, owner_timeout_at, total_cases;
static unsigned report_lines, report_batches, power_off_calls;
static void test_info(const char *fmt,...);
static bool probe_active(void);
static void inject_guard(unsigned kind);
static void test_wait(unsigned low, bool after);
static int gpiod_set_raw_value(int pin, int value);
static int gpiod_direction_output_raw(int pin, int value);
static void udelay(unsigned us);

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
static void usleep_range(unsigned low,unsigned high) {
 test_wait(low,false);bus.elapsed+=high;jiffies=(unsigned long)(bus.elapsed/1000);test_wait(low,true);
}
static int bosa_read_reg(unsigned reg) { u8 v; test_before(); int r=memory_read(&bus,reg,&v); test_after(); return r?r:v; }
static int bosa_write_reg(unsigned reg,u8 value) { test_before(); int r=memory_write(&bus,reg,value); test_after(); return r; }
static int luna_gpio_drive(int pin,bool level,const char *what) {
 if(gpio_error) return -EIO;
 if(pin==laser_tx_pwr) {power_level=level;if(level)power_off_calls++;} else disable_level=level;
 return 0;
}
static int luna_quiesce_begin_locked(void) {
 disable_level=1;fake_ddir=0;fake_us=GPON_US_CFG_BEN_POLAR;fake_process=fake_gate=0;
 luna_activation_ready=false;return gpio_error?-EIO:0;
}
static int luna_quiesce_finish_locked(int error) { return error; }
static int luna_quiesce_locked(void) { return luna_quiesce_finish_locked(luna_quiesce_begin_locked()); }
static int luna_activate_locked(bool changed) {
 activation_calls++;
 assert(luna_hg1_optics_ready && bosa_laser_up && !gpon_hold && !laser_off && !skip_bosa);
 if(activate_error) return -EIO;
 disable_level=0; return 0;
}
static void luna_resume_poll(void) {}
static int request_firmware_direct(const struct firmware **out,const char *name,void *device) {
 if(firmware_error) return firmware_error;
 assert(!strcmp(name,"hg1-rtl8290b.bin")); *out=&fw; return 0;
}
static void release_firmware(const struct firmware *f) {}
static int gpiod_get_raw_value(int pin) {
 if(probe_active() && entry_bad) {entry_bad=false;fake_gate=1;}
 return pin==laser_tx_pwr?power_level:disable_level;
}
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
 g0_result=low_error=high_error=0;g0_level_model=1;
 high_error_at=high_bad_at=0;
 low_bad=high_bad=late_low=entry_bad=gate_on_g0=false;
 low_writes=high_writes=g0_writes=micro_waits=probe_waits=0;
 wait_fault_at=wait_fault_kind=micro_fault_at=overflow_at=timeout_at=owner_timeout_at=0;
 hg1_gpio13_low=false;
 report_lines=report_batches=power_off_calls=0;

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


static bool probe_active(void) { return hg1_adc.active; }
static void test_info(const char *fmt,...) {
 if(strncmp(fmt,"luna-gpon: RAM ADC sample=",sizeof("luna-gpon: RAM ADC sample=")-1) &&
    strncmp(fmt,"luna-gpon: RAM GPIO0 timing",sizeof("luna-gpon: RAM GPIO0 timing")-1) &&
    strncmp(fmt,"luna-gpon: RAM GPIO13 compare",sizeof("luna-gpon: RAM GPIO13 compare")-1))return;
 assert(power_off_calls==1 && !hg1_adc.active && !hg1_opt.running);
 assert(power_level==1 && disable_level==1 && !luna_activation_ready && !bosa_laser_up);
 assert(gpon_hold && laser_off && skip_bosa);
 report_lines++;
 if(!strncmp(fmt,"luna-gpon: RAM GPIO13 compare",sizeof("luna-gpon: RAM GPIO13 compare")-1))report_batches++;
}
static void inject_guard(unsigned kind) {
 switch(kind) {
 case 0: power_level=-1;break;
 case 1: disable_level=hg1_gpio13_low?1:0;break;
 case 2: fake_pdir=1;break;
 case 3: fake_ddir=1;break;
 case 4: fake_select&=~BIT(0);break;
 case 5: fake_select&=~BIT(13);break;
 case 6: fake_mode^=BIT(19);break;
 case 7: fake_us=0;break;
 case 8: fake_process=1;break;
 case 9: fake_gate=1;break;
 case 10: gpon_hold=false;break;
 case 11: laser_off=false;break;
 case 12: skip_bosa=false;break;
 case 13: luna_hg1_optics_ready=true;break;
 case 14: luna_activation_ready=true;break;
 case 15: bosa_laser_up=1;break;
 default:assert(0);
 }
}
static void test_before(void) {
 if(!probe_active()) return;
 probe_calls++;
 if(probe_calls==io_fault_at)bus.fail_at=bus.calls+1;
}
static void test_after(void) {
 if(!probe_active())return;
 if(probe_calls==guard_fault_at)inject_guard(guard_fault_kind);
 if(probe_calls==overflow_at)hg1_adc.count=HG1_ADC_SAMPLES;
 if(probe_calls==timeout_at)bus.elapsed+=500001;
 if(probe_calls==owner_timeout_at)hg1_opt.deadline=ktime_get_ns();
}
static int gpiod_set_raw_value(int pin,int value) {
 assert(pin==laser_tx_dis && (value==0||value==1));
 if(value) {
  high_writes++;
  unsigned error_at=high_error_at?high_error_at:(hg1_gpio13_low?1:2);
  unsigned bad_at=high_bad_at?high_bad_at:(hg1_gpio13_low?1:2);
  disable_level=(high_bad&&high_writes==bad_at)?0:1;
  return high_writes==error_at?high_error:0;
 }
 low_writes++;disable_level=low_bad?1:0;return low_error;
}
static int gpiod_direction_output_raw(int pin,int value) {
 assert(pin==laser_tx_pwr && !value);g0_writes++;
 fake_pdir=0;power_level=g0_level_model;
 if(gate_on_g0)fake_gate=1;
 return g0_result;
}
static void test_wait(unsigned low,bool after) {
 if(!probe_active())return;
 if(low<1000) {
  if(!after)micro_waits++;
  if(after && late_low)power_level=0;
  if(after && micro_waits==micro_fault_at)fake_gate=1;
 } else {
  if(!after)probe_waits++;
  if(after && probe_waits==wait_fault_at)inject_guard(wait_fault_kind);
 }
}
static void udelay(unsigned us) {test_wait(us,false);bus.elapsed+=us;test_wait(us,true);}
static void stopped(int expected) {
 assert(hg1_opt.attempted && !hg1_opt.running && hg1_opt.error==expected);
 assert(!luna_hg1_optics_ready && !luna_activation_ready && !bosa_laser_up);
 assert(gpon_hold && laser_off && skip_bosa && power_level && disable_level);
 assert(!activation_calls && !hg1_adc.active && high_writes>=1 && low_writes<=1);
 assert(report_lines>0 && report_batches==1);
 unsigned lines=report_lines;
 hg1_adc_report();assert(report_lines==lines && report_batches==1);
 unsigned calls=bus.calls,low=low_writes,high=high_writes,g0=g0_writes;
 assert(hg1_optics_start_locked()==expected && bus.calls==calls);
 assert(low_writes==low && high_writes==high && g0_writes==g0);
 total_cases++;
}
static void has_boundary_error(int expected) {
 bool found=false;
 for(unsigned i=0;i<hg1_adc.count;i++)if(hg1_adc.samples[i].rc==expected)found=true;
 assert(found);
}
int main(void) {
 unsigned transactions[2],waits[2];
 for(unsigned arm=0;arm<2;arm++) {
  reset(0);hg1_gpio13_low=arm;g0_level_model=arm?0:1;
  int expected=arm?-ECANCELED:-EIO;
  assert(hg1_optics_start_locked()==expected);transactions[arm]=probe_calls;waits[arm]=probe_waits;
  assert(g0_writes==1 && low_writes==arm && micro_waits==2 && probe_calls>100);
  assert(high_writes==(arm?1:2) && low_writes+high_writes==2);
  stopped(expected);
  /* A complete successful GPIO0 predicate must still force shutdown. */
  reset(0);hg1_gpio13_low=arm;g0_level_model=0;
  assert(hg1_optics_start_locked()==-ECANCELED);stopped(-ECANCELED);
  /* Preserve an immediate mismatch if the later observations go low. */
  reset(0);hg1_gpio13_low=arm;late_low=true;
  assert(hg1_optics_start_locked()==-EIO);assert(micro_waits==2);stopped(-EIO);
  /* A failed low request can have changed the pin. Cleanup must still run. */
  if(arm) {
   reset(0);hg1_gpio13_low=1;low_error=-ENXIO;
   assert(hg1_optics_start_locked()==-ENXIO && low_writes==1 && !probe_calls && !g0_writes);
   stopped(-ENXIO);
   reset(0);hg1_gpio13_low=1;low_bad=true;
   assert(hg1_optics_start_locked()==-EIO && !probe_calls && !g0_writes);stopped(-EIO);
  } else {
   reset(0);high_error=-ENXIO;high_error_at=1;
   assert(hg1_optics_start_locked()==-ENXIO && high_writes==2 && !probe_calls && !g0_writes);
   stopped(-ENXIO);
   reset(0);high_bad=true;high_bad_at=1;
   assert(hg1_optics_start_locked()==-EIO && high_writes==2 && !probe_calls && !g0_writes);
   stopped(-EIO);
  }
  /* Clean-up failures win over the diagnostic sentinel, never an earlier error. */
  reset(0);hg1_gpio13_low=arm;g0_level_model=0;high_error=-ENXIO;
  assert(hg1_optics_start_locked()==-ENXIO);stopped(-ENXIO);
  reset(0);hg1_gpio13_low=arm;high_error=-ENXIO;
  assert(hg1_optics_start_locked()==-EIO);stopped(-EIO);
  reset(0);hg1_gpio13_low=arm;g0_level_model=0;high_bad=true;
  assert(hg1_optics_start_locked()==-EIO);stopped(-EIO);
  reset(0);hg1_gpio13_low=arm;entry_bad=true;
  assert(hg1_optics_start_locked()==-EPERM && !low_writes && !probe_calls && !g0_writes);
  has_boundary_error(-EPERM);stopped(-EPERM);
  /* G0-EIO must not conceal loss of an independent controller gate. */
  reset(0);hg1_gpio13_low=arm;gate_on_g0=true;
  assert(hg1_optics_start_locked()==-EIO && !micro_waits);has_boundary_error(-EPERM);stopped(-EIO);
  reset(0);hg1_gpio13_low=arm;micro_fault_at=1;
  assert(hg1_optics_start_locked()==-EIO && micro_waits==1);has_boundary_error(-EPERM);stopped(-EIO);
  reset(0);hg1_gpio13_low=arm;g0_level_model=0;micro_fault_at=1;
  assert(hg1_optics_start_locked()==-EPERM && micro_waits==1);stopped(-EPERM);
  /* Exhaustion after a transaction rejects the next one but not restoration. */
  reset(0);hg1_gpio13_low=arm;overflow_at=1;
  assert(hg1_optics_start_locked()==-ENOSPC && probe_calls==1 && !g0_writes);stopped(-ENOSPC);
  reset(0);hg1_gpio13_low=arm;timeout_at=1;
  assert(hg1_optics_start_locked()==-ETIMEDOUT && probe_calls==1 && !g0_writes);stopped(-ETIMEDOUT);
  reset(0);hg1_gpio13_low=arm;owner_timeout_at=1;
  assert(hg1_optics_start_locked()==-ETIMEDOUT && probe_calls==1 && !g0_writes);stopped(-ETIMEDOUT);
  /* Every real synthetic ADC transaction can fail or expose inhibit drift. */
  for(unsigned i=1;i<=transactions[arm];i++) {
   reset(0);hg1_gpio13_low=arm;io_fault_at=i;
   assert(hg1_optics_start_locked()==-EIO && probe_calls==i && !g0_writes);stopped(-EIO);
   for(unsigned k=0;k<16;k++) {
    reset(0);hg1_gpio13_low=arm;guard_fault_at=i;guard_fault_kind=k;
    assert(hg1_optics_start_locked()==-EPERM && probe_calls==i && !g0_writes);
    has_boundary_error(-EPERM);stopped(-EPERM);
   }
  }
  /* Each matched wait can observe a new inhibit failure. After G0-EIO,
   * the earlier operation error remains, while the observation stops. */
  for(unsigned i=1;i<=waits[arm];i++)for(unsigned k=0;k<16;k++) {
   reset(0);hg1_gpio13_low=arm;g0_level_model=arm?0:1;wait_fault_at=i;wait_fault_kind=k;
   int result=hg1_optics_start_locked();
   assert(result==((g0_writes&&!arm)?-EIO:-EPERM));
   assert(probe_waits==i);has_boundary_error(-EPERM);stopped(result);
  }
 }
 assert(transactions[0]==transactions[1] && waits[0]==waits[1]);
 /* Missing firmware and an early cold failure have no diagnostic report. */
 reset(0);firmware_error=-ENOENT;assert(hg1_optics_start_locked()==-ENOENT);
 hg1_adc_report();assert(!report_lines && !report_batches && !activation_calls);
 reset(1);assert(hg1_optics_start_locked()==-EIO && !hg1_adc.active);
 hg1_adc_report();assert(!report_lines && !report_batches && !activation_calls);
#ifndef HG1_RUNTIME_MIPS
 printf("GPIO13 comparison: PASS; %u cases; %u ADC transactions and %u matched waits per arm; simulated hardware boundaries only.\n",total_cases,transactions[0],waits[0]);
#else
 puts("GPIO13 comparison on big-endian MIPS: PASS; simulated hardware boundaries, not ASIC or electrical emulation.");
#endif
 return 0;
}
