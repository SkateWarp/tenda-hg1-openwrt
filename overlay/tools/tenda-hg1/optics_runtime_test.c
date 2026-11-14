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
static int bosa_read_reg(unsigned reg) { u8 v; int r=memory_read(&bus,reg,&v); return r?r:v; }
static int bosa_write_reg(unsigned reg,u8 value) { return memory_write(&bus,reg,value); }
static int luna_gpio_drive(int pin,bool level,const char *what) {
 if(gpio_error) return -EIO;
 if(pin==laser_tx_pwr) power_level=level; else disable_level=level;
 return 0;
}
static int luna_quiesce_begin_locked(void) { disable_level=1; return gpio_error?-EIO:0; }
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
static unsigned gpon_rd(unsigned reg) { return reg==0x2010?capture[0]:capture[2+(reg-0x2400)/4]; }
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
 memset(&hg1_opt,0,sizeof(hg1_opt));memset(file_data,0,sizeof(file_data));
 memory_setup(&bus,fail,0);memset(capture,0,sizeof(capture));
 file_data[512]=133;file_data[264]=0x9c;file_data[265]=0x40;file_data[1440]=1;file_data[1356]=0x20;
 luna_hg1=luna_driver_ready=luna_hg1_rx_staged=luna_hg1_identity_staged=true;
 luna_stopping=luna_hg1_optics_ready=false;gpon_hold=laser_off=skip_bosa=true;
 gpon_fsm_state=1;power_level=disable_level=1;activation_calls=activate_error=gpio_error=firmware_error=0;
 jiffies=0;capture_writes=omci_publications=0;fw.size=sizeof(file_data);
}
int main(void) {
 unsigned cold_calls,service_calls,faults=0;
 reset(0);assert(!hg1_optics_start_locked());cold_calls=bus.calls;
 assert(hg1_opt.running && hg1_opt.sequence.cold_configured && hg1_opt.sequence.post_cold_configured);
 assert(!power_level && !disable_level && activation_calls==1);
 assert(!hg1_optics_start_locked() && bus.calls==cold_calls && activation_calls==1);
 hg1_optics_service_locked();assert(hg1_opt.running && hg1_opt.ddm_cycles==1 && hg1_optics_valid()==29);
 bus.elapsed+=4000000;jiffies+=4000;hg1_optics_service_locked();
 assert(hg1_opt.running && hg1_opt.ddm_cycles==2 && hg1_optics_valid()==31);
 struct seq_file output={0};unsigned calls=bus.calls;hg1_optics_show(&output,NULL);
 assert(bus.calls==calls);
#ifndef HG1_RUNTIME_MIPS
 assert(strstr(output.text,"\"running\":1") && strstr(output.text,"\"valid_channels\":31"));
#endif
 jiffies+=16000;assert(!hg1_optics_valid());
 hg1_optics_stop_locked(0);assert(!hg1_opt.running && !luna_hg1_optics_ready && power_level && disable_level);
 calls=bus.calls;assert(hg1_optics_start_locked()==-EALREADY && bus.calls==calls);
 /* Every cold byte transaction, including writes that reached the device. */
 for(unsigned applied=0;applied<2;applied++) for(unsigned i=1;i<=cold_calls;i++) {
  reset(i);bus.scenario=applied?4:0;assert(hg1_optics_start_locked()==-EIO);
  assert(!hg1_opt.running && !luna_hg1_optics_ready && power_level && disable_level && gpon_hold);
  assert(bus.calls==i && !activation_calls);calls=bus.calls;
  assert(hg1_optics_start_locked()==-EIO);hg1_optics_service_locked();assert(calls==bus.calls);faults++;
 }
 reset(0);assert(!hg1_optics_start_locked());calls=bus.calls;hg1_optics_service_locked();service_calls=bus.calls-calls;
 for(unsigned i=1;i<=service_calls;i++) {
  reset(0);assert(!hg1_optics_start_locked());bus.fail_at=bus.calls+i;
  hg1_optics_service_locked();assert(hg1_opt.error==-EIO && !hg1_opt.running && power_level && disable_level);
  assert(!hg1_optics_valid());calls=bus.calls;hg1_optics_service_locked();assert(calls==bus.calls);faults++;
 }
 reset(0);fw.size--;assert(hg1_optics_start_locked()==-EINVAL && !bus.calls && !hg1_opt.attempted);
 reset(0);file_data[512]=132;assert(hg1_optics_start_locked()==-EINVAL && !bus.calls);
 reset(0);firmware_error=-ENOENT;assert(hg1_optics_start_locked()==-ENOENT && !bus.calls);
 reset(0);luna_hg1_identity_staged=false;assert(hg1_optics_start_locked()==-EAGAIN && !bus.calls);
 reset(0);bus.registers[0x394]=0;assert(hg1_optics_start_locked()==-ENODEV && !bus.writes && !activation_calls);
 reset(0);gpio_error=1;assert(hg1_optics_start_locked()==-EIO && !bus.calls);
 reset(0);activate_error=1;assert(hg1_optics_start_locked()==-EIO && power_level && disable_level);
 reset(0);assert(!hg1_optics_start_locked());bus.registers[0x31d]=0;gpon_fsm_state=5;
 hg1_optics_service_locked();assert(hg1_opt.running && hg1_opt.sequence.fsu_pending);
 bus.elapsed+=31000000;jiffies+=31000;hg1_optics_service_locked();assert(hg1_opt.error==-ETIMEDOUT && !hg1_opt.running);
 /* No-fiber O1 is not an FSU timeout; it can wait for registration. */
 reset(0);assert(!hg1_optics_start_locked());bus.registers[0x31d]=0;
 bus.elapsed+=60000000;jiffies+=60000;hg1_optics_service_locked();assert(hg1_opt.running);
 /* Pending FSU must not starve the independent DDMI sampling cycle. The
  * status still reports pending; sampling neither retries nor reactivates. */
 reset(0);assert(!hg1_optics_start_locked());bus.registers[0x31d]=0x43;
 calls=bus.calls;hg1_optics_service_locked();service_calls=bus.calls-calls;
 assert(hg1_opt.running && hg1_opt.sequence.fsu_pending && hg1_opt.ddm_cycles==1);
 assert(hg1_optics_valid()==29 && activation_calls==1 && !capture_writes);
 hg1_optics_service_locked();assert(hg1_opt.ddm_cycles==1);
 bus.elapsed+=3000000;jiffies+=3000;hg1_optics_service_locked();
 assert(hg1_opt.running && hg1_opt.sequence.fsu_pending && hg1_opt.ddm_cycles==2);
 assert(hg1_optics_valid()==31 && activation_calls==1 && !capture_writes);
 /* The captured stock cycle has a zero TX accumulator before bursts.
  * Preserve other channels without inventing a dBm value or ending FSU. */
 reset(0);assert(!hg1_optics_start_locked());bus.registers[0x31d]=0x43;
 bus.registers[0x3b3]=bus.registers[0x3b4]=bus.registers[0x3b5]=0;
 hg1_optics_service_locked();
 assert(hg1_opt.running && !hg1_opt.error && hg1_opt.sequence.fsu_pending);
 assert(hg1_optics_valid()==29 && !hg1_opt.sample.tx_power);
 assert(!(luna_optic_last.have & GPON_OPTIC_TX) && activation_calls==1);
 /* Any I/O fault during a pending-FSU service still stops acquisition and
  * clears samples; a subsequent service must not perform another bus call. */
 for(unsigned i=1;i<=service_calls;i++) {
  reset(0);assert(!hg1_optics_start_locked());bus.registers[0x31d]=0x43;
  bus.fail_at=bus.calls+i;hg1_optics_service_locked();
  assert(hg1_opt.error==-EIO && !hg1_opt.running && power_level && disable_level);
  assert(!hg1_optics_valid() && activation_calls==1);calls=bus.calls;
  hg1_optics_service_locked();assert(calls==bus.calls);faults++;
 }
 /* Exercise exact capture range/stride and the stock grouping criteria. */
 reset(0);file_data[1560]=3;assert(!hg1_optics_start_locked());gpon_fsm_state=5;
 capture[2]=(1u<<23)|(2u<<24);capture[3]=(50u<<16)|1;
 capture[4]=(1u<<23)|(2u<<24);capture[5]=(100u<<16)|51;
 bus.elapsed+=6000000;jiffies+=6000;hg1_optics_service_locked();
 assert(hg1_opt.running && capture_writes==3 && hg1_opt.bandwidth_cycles==1);
#ifdef HG1_RUNTIME_MIPS
 puts("Optical runtime on big-endian MIPS: PASS; simulated hardware boundaries; target libc/CP0 not emulated.");
#else
 printf("Optical runtime: PASS; %u injected I/O failures; lifecycle, cache age, FSU timeout, capture, and refusal tests. Simulated boundaries only.\n",faults);
#endif
 return 0;
}
