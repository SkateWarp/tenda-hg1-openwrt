/* SPDX-License-Identifier: GPL-2.0-only */
/* Execute the actual kernel owner with a synthetic optical bus, firmware,
 * GPIOs, clock, and GPON boundary. This is not an ASIC or electrical model. */
#include "hg1_optics_sequence.h"
#include "hg1_optics_replay.c"
#include "gpon_range_gate.h"
#include <stdarg.h>
#include <stdio.h>
#include <assert.h>
#define CONFIG_LUNA_HG1_OPTICS 1
#define lockdep_assert_held(x) ((void)(x))
#define mutex_lock(x) ((void)(x))
#define mutex_unlock(x) ((void)(x))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define time_after(a,b) ((long)((b)-(a)) < 0)
#define time_after_eq(a,b) ((long)((a)-(b)) >= 0)
#define msecs_to_jiffies(x) ((unsigned long)(x))
#define jiffies_to_msecs(x) ((unsigned)(x))
#define pr_err(...) ((void)0)
#define pr_info(...) ((void)0)
#define timer_pending(timer) (*(timer))
#define module_param_cb(...)
#define MODULE_PARM_DESC(...)
#define NSEC_PER_MSEC 1000000UL
#define GPON_BWMAP_CTRL 0x200c
#define GPON_GTC_US_CFG 0x5014
#define GPON_GTC_US_PROC_MODE 0x5200
#define GPON_GTC_US_PLOAM_CFG 0x5100
#define GPON_GTC_US_WRITE_PROTECT 0x5018
#define GPON_US_CFG_BEN_POLAR BIT(3)
#define GPON_US_CFG_VAL 0x0c18
#define GPON_US_PLM_CRC_GEN_EN BIT(1)
#define GPON_US_PLM_ONUID_OVRD BIT(0)
#define GPON_US_WP_UNLOCK 0xcc19
#define GPON_US_WP_LOCK 0
#define PLM_US_QUEUE_NOMSG 7
#define PI_PONIP_CTL_US 0x20d8
#define SOC_IO_GPIO_EN 0x48
#define SOC_IO_MODE_EN 0x23018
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
static int offload_error;
static bool luna_hg1,luna_driver_ready,luna_stopping,luna_hg1_rx_staged,luna_hg1_identity_staged;
static bool luna_hg1_optics_ready,gpon_hold,laser_off,skip_bosa;
static bool luna_activation_ready,force_laser,datapath_rearm,optics_self_managed;
static bool luna_nic_reset_pending;
static bool generic_bosa;
static int generic_calibrations;
static unsigned tx_config, tx_process, tx_gate;
static unsigned pad_select, pad_mode, disable_edges;
static unsigned event_reads;
static unsigned cold_sample_reads, cold_empty_mask;
static unsigned gate_reads, gate_busy_remaining, gate_busy_polls, gate_waits;
static unsigned gate_commands, gate_sampling, gate_interval_count;
static bool gate_stuck, gate_last_busy, gate_shutdown_error;
static u64 gate_low_at, gate_intervals[4];
static enum { GATE_OK, GATE_IO, GATE_BUS_TIMEOUT, GATE_BUS_AGAIN, GATE_GUARD, GATE_STOP,
              GATE_BUDGET,
              GATE_ERC_PENDING } gate_fault;
#ifdef HG1_OPTICS_TRACE_ONLY
#define trace(op,a,b) printf("%c:%u:%u\n",op,(unsigned)(a),(unsigned)(b))
#else
#define trace(op,a,b) ((void)0)
#endif
static int event_disable_level;
static bool power_output, initial_power_requires_reset;
static unsigned initial_power_requests, initial_power_delay_us, bosa_resets;
static unsigned final_power_requests, high_final_readbacks, firmware_requests, firmware_releases;
static bool gpon_fsm_timer;
static u64 initial_power_settles_at;
static int initial_power_error;
static u8 gpon_sn_bytes[8];
enum tx_fault {
 TX_OK, TX_DISABLE_SET, TX_DISABLE_READ, TX_ADC_GUARD, TX_ADC_TIMEOUT,
 TX_POWER_WRITE, TX_RESTORE_SET, TX_RESTORE_HIGH, TX_REQUIESCE_HIGH,
 TX_IDENTITY_GATE, TX_RELEASE_HIGH, TX_RELEASE_GATE, TX_POWER_DIRECTION,
 TX_INITIAL_POWER_GATE, TX_EVENT_GATE, TX_ADC_BUS_TIMEOUT, TX_EVENT_BUS_TIMEOUT,
 TX_ADC_TIMEOUT_ONCE, TX_ADC_TIMEOUT_SHUTDOWN
};
static enum tx_fault tx_fault;
static enum recovery_fault {
 RECOVERY_OK, RECOVERY_SETTER_ERROR, RECOVERY_STOP_OFFLOAD, RECOVERY_POWER_LOW,
 RECOVERY_TIMER_PENDING, RECOVERY_EXPIRED, RECOVERY_BUDGET_TIGHT
} recovery_fault;
static struct { bool hold; } luna_ploam_cfg_live;
static unsigned capture[66],capture_writes,omci_publications;
static u64 ktime_get_ns(void) { return bus.elapsed*1000; }
static void usleep_range(unsigned low,unsigned high) {
 trace('D',low,high);
 if (!disable_level && gate_last_busy) {
  assert(low==10000 && high==10200);
  gate_waits++;
  if (gate_fault==GATE_GUARD) tx_process=1;
  if (gate_fault==GATE_STOP) luna_stopping=true;
  if (gate_fault==GATE_BUDGET) bus.elapsed=15000000;
 }
 bus.elapsed+=high;
 jiffies=(unsigned long)(bus.elapsed/1000);
 if (initial_power_settles_at && tx_fault==TX_INITIAL_POWER_GATE) tx_gate=1;
}
static int bosa_read_reg(unsigned reg) {
 u8 v; int r=memory_read(&bus,reg,&v);
 if (!disable_level && reg==0x30e) gate_sampling++;
 if (!r && reg==0x253 && !disable_level) {
  gate_reads++;
  if (gate_reads==4 && gate_fault==GATE_IO) return -EIO;
  if (gate_reads==4 && gate_fault==GATE_BUS_TIMEOUT) return -ETIMEDOUT;
  if (gate_reads==4 && gate_fault==GATE_BUS_AGAIN) return -EAGAIN;
  gate_last_busy=gate_stuck || gate_busy_remaining;
  if (gate_last_busy) {
   gate_busy_polls++;
   if (gate_busy_remaining) gate_busy_remaining--;
   v|=0x10;
  }
  if (gate_fault==GATE_ERC_PENDING) bus.registers[0x31d]&=~4;
 }
 if (!r && reg>=0x30b && reg<=0x30d) {
  if (cold_sample_reads<20 && (cold_empty_mask&BIT(cold_sample_reads))) v=0;
  if (reg==0x30d) cold_sample_reads++;
 }
 if (reg==0x385 && !r) {
  power_level=1;
  event_reads++;
  event_disable_level=disable_level;
  if (tx_fault==TX_EVENT_GATE) tx_gate=1;
 }
 if(reg==0x253 && disable_level==0 && tx_fault==TX_ADC_GUARD)
  tx_process=1;
 if(reg==0x253 && disable_level==0 && (tx_fault==TX_ADC_TIMEOUT ||
    tx_fault==TX_ADC_TIMEOUT_ONCE || tx_fault==TX_ADC_TIMEOUT_SHUTDOWN)) {
  bus.elapsed+=500000;
  if(tx_fault==TX_ADC_TIMEOUT_ONCE) tx_fault=TX_OK;
 }
 if(reg==0x253 && disable_level==0 && tx_fault==TX_ADC_BUS_TIMEOUT)
  return -ETIMEDOUT;
 trace('R',reg,r?r:v);
 return r?r:v;
}
static int bosa_write_reg(unsigned reg,u8 value) {
 trace('W',reg,value);
 if (!disable_level) {
  assert(!gate_last_busy);
  if (reg==0x24d && value==0xb0) gate_commands++;
 }
 if(reg==0x259 && disable_level==0 && tx_fault==TX_EVENT_BUS_TIMEOUT)
  return -ETIMEDOUT;
 int rc=memory_write(&bus,reg,value);
 if (!rc && reg==0x399 && (value&1)) {
  bosa_resets++;
  if (initial_power_requires_reset) power_level=0;
 }
 return rc;
}
static int gpiod_get_raw_value(int pin) {
 if (pin==laser_tx_dis) return disable_level;
 if (initial_power_settles_at && bus.elapsed>=initial_power_settles_at) {
  initial_power_settles_at=0;
  power_level=0;
 }
 return power_level;
}
static int gpiod_get_direction(int pin) {
 return pin==laser_tx_pwr && (!power_output || tx_fault==TX_POWER_DIRECTION) ? 1 : 0;
}
static int gpiod_direction_output_raw(int pin,int level) {
 assert(pin==laser_tx_pwr && !level);
 assert(tx_config==GPON_US_CFG_BEN_POLAR && !tx_process && !tx_gate);
 if (!disable_level) {
  final_power_requests++;
  if (tx_fault==TX_POWER_WRITE) return -ENXIO;
  if (recovery_fault==RECOVERY_SETTER_ERROR) return -EIO;
  power_level=high_final_readbacks>0;
  if (power_level) high_final_readbacks--;
  return 0;
 }
 initial_power_requests++;
 if (initial_power_error) return initial_power_error;
 power_output=true;
 if (power_level && initial_power_delay_us)
  initial_power_settles_at=bus.elapsed+initial_power_delay_us;
 else if (!initial_power_requires_reset)
  power_level=0;
 return 0;
}
static int gpiod_set_raw_value(int pin,int level) {
 assert(pin==laser_tx_dis && !luna_activation_ready);
 if (!level) gate_low_at=ktime_get_ns();
 else if (!disable_level) {
  assert(gate_interval_count<4);
  gate_intervals[gate_interval_count++]=ktime_get_ns()-gate_low_at;
 }
 if (level) gate_last_busy=false;
 disable_level=level;
 disable_edges++;
 if (!level && tx_fault==TX_DISABLE_SET) return -EIO;
 if (!level && tx_fault==TX_DISABLE_READ) disable_level=1;
 if (level && tx_fault==TX_RESTORE_SET) return -EACCES;
 if (level && tx_fault==TX_RESTORE_HIGH) power_level=1;
 return 0;
}
static int luna_gpio_drive(int pin,bool level,const char *what) {
 if(gpio_error) return -EIO;
 if(pin==laser_tx_pwr) {
  if(!level && power_level && disable_level) return -EIO;
  if(level) initial_power_settles_at=0;
  power_level=level;
  power_output=true;
  if(level && tx_fault==TX_ADC_TIMEOUT_SHUTDOWN) offload_error=-EBUSY;
  if(level && gate_shutdown_error && gate_busy_polls) offload_error=-EBUSY;
  if (level && final_power_requests==1) {
   switch (recovery_fault) {
   case RECOVERY_STOP_OFFLOAD: offload_error=-EBUSY; break;
   case RECOVERY_POWER_LOW: power_level=0; break;
   case RECOVERY_TIMER_PENDING: gpon_fsm_timer=true; break;
   case RECOVERY_EXPIRED: bus.elapsed=15000000; break;
   case RECOVERY_BUDGET_TIGHT:
    if (bus.elapsed<14999000) bus.elapsed=14999000;
    break;
   default: break;
   }
  }
 } else {
  disable_level=level;
  if(!level && tx_fault==TX_RELEASE_HIGH) power_level=1;
  if(!level && tx_fault==TX_RELEASE_GATE) tx_gate=1;
 }
 return 0;
}
static int luna_quiesce_begin_locked(void) {
 luna_activation_ready=false; tx_config=GPON_US_CFG_BEN_POLAR; tx_process=tx_gate=0;
 disable_level=1;
 if(luna_hg1_optics_ready && tx_fault==TX_REQUIESCE_HIGH) power_level=1;
 return gpio_error?-EIO:0;
}
static int luna_quiesce_finish_locked(int error) { return error ?: offload_error; }
static int luna_quiesce_locked(void) {
 int ret = luna_quiesce_begin_locked();
 return luna_quiesce_finish_locked(ret ?: (luna_hg1_optics_ready ? activate_error : 0));
}
static void luna_resume_poll(void) {}
struct delayed_work {
 bool pending;
 unsigned long delay;
};
static struct delayed_work gpon_optical_work;
static bool schedule_delayed_work(struct delayed_work *work, unsigned long delay)
{
 if (work->pending)
  return false;
 work->pending = true;
 work->delay = delay;
 return true;
}
static bool cancel_delayed_work(struct delayed_work *work)
{
 bool pending = work->pending;

 work->pending = false;
 return pending;
}

static int request_firmware_direct(const struct firmware **out,const char *name,void *device) {
 firmware_requests++;
 if(firmware_error) return firmware_error;
 assert(!strcmp(name,"hg1-rtl8290b.bin")); *out=&fw; return 0;
}
static void release_firmware(const struct firmware *f) { assert(f==&fw); firmware_releases++; }
static unsigned gpon_rd(unsigned reg) {
 if(reg==GPON_GTC_US_CFG) return tx_config;
 if(reg==GPON_GTC_US_PROC_MODE) return tx_process;
 if(reg==0x2010) return capture[0];
 assert(reg>=0x2400 && reg<0x2500 && !(reg&3));
 return capture[2+(reg-0x2400)/4];
}
static unsigned pi_rd(unsigned reg) { assert(reg==PI_PONIP_CTL_US); return tx_gate; }
static bool luna_upstream_closed(void) {
 return gpon_rd(GPON_GTC_US_CFG) == GPON_US_CFG_BEN_POLAR &&
        !(gpon_rd(GPON_GTC_US_PROC_MODE) & BIT(0)) &&
        !(pi_rd(PI_PONIP_CTL_US) & BIT(0));
}
static unsigned sw_rd(unsigned reg) {
 if(reg==SOC_IO_GPIO_EN) return pad_select;
 assert(reg==SOC_IO_MODE_EN); return pad_mode;
}
static void gpon_wr(unsigned reg,unsigned value) {
 if(reg==GPON_BWMAP_CTRL) { capture_writes++; return; }
 assert(reg==GPON_GTC_US_PLOAM_CFG || reg==GPON_GTC_US_WRITE_PROTECT);
}
static void gpon_wr_us_protected(unsigned reg, unsigned value) {
 assert(reg==GPON_GTC_US_CFG);
 assert(luna_activation_ready && !disable_level && !power_level);
 tx_config=value;
 activation_calls++;
}
static void gpon_field(unsigned reg, unsigned hi, unsigned lo, unsigned value) {
 assert(reg==GPON_GTC_US_PROC_MODE && hi==0 && lo==0 && value==1);
 tx_process=value;
}
static bool gpon_sn_is_set(const u8 *sn) { return sn[0] != 0; }
static bool bosa_regs_live(void) { return generic_bosa; }
static int luna_gn_calibrate_locked(void) { generic_calibrations++; return -ENODEV; }
static void gpon_apply_identity_change(void) {
 assert(tx_config==GPON_US_CFG_BEN_POLAR && !tx_process && !tx_gate);
 if(tx_fault==TX_IDENTITY_GATE) tx_gate=1;
}
static int gpon_send_cpu_ploam(u8 queue, const u8 *packet) {
 assert(queue==PLM_US_QUEUE_NOMSG && packet[0]==0xff && packet[1]==4 && tx_process);
 return 0;
}
static void gpon_us_feed_rearm(void) { assert(luna_activation_ready); }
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
#include "luna_hg1_optics.h"
#include "luna_activation.inc"
#include "luna_hg1_optics.inc"
static void reset(unsigned fail) {
 memset(&hg1_opt,0,sizeof(hg1_opt));memset(file_data,0,sizeof(file_data));
 memory_setup(&bus,fail,0);memset(capture,0,sizeof(capture));
 file_data[512]=133;file_data[264]=0x9c;file_data[265]=0x40;file_data[1440]=1;file_data[1356]=0x20;
 luna_hg1=luna_driver_ready=luna_hg1_rx_staged=luna_hg1_identity_staged=true;
 luna_stopping=luna_hg1_optics_ready=false;bosa_laser_up=0;gpon_hold=laser_off=skip_bosa=true;
 luna_activation_ready=false; luna_ploam_cfg_live.hold=true;gpon_sn_bytes[0]=1;
 tx_config=GPON_US_CFG_BEN_POLAR;tx_process=tx_gate=0;
 pad_select=BIT(0)|BIT(13);pad_mode=0x01024040;disable_edges=0;tx_fault=TX_OK;
 event_reads=cold_sample_reads=cold_empty_mask=0;event_disable_level=-1;
 gate_reads=gate_busy_remaining=gate_busy_polls=gate_waits=0;
 gate_commands=gate_sampling=gate_interval_count=0;
 gate_stuck=gate_last_busy=gate_shutdown_error=false;
 gate_fault=GATE_OK;gate_low_at=0;memset(gate_intervals,0,sizeof(gate_intervals));
 initial_power_requests=initial_power_delay_us=bosa_resets=0;
 final_power_requests=high_final_readbacks=firmware_requests=firmware_releases=0;
 recovery_fault=RECOVERY_OK;gpon_fsm_timer=false;
 initial_power_settles_at=0;initial_power_error=0;
 initial_power_requires_reset=false;
 power_output=generic_bosa=optics_self_managed=false;generic_calibrations=0;
 gpon_fsm_state=1;power_level=0;disable_level=1;activation_calls=activate_error=gpio_error=firmware_error=0;
 offload_error=0;
 gpon_optical_work = (struct delayed_work){};
 hg1_optics_worker_runs = 0;
 jiffies=0;capture_writes=omci_publications=0;fw.size=sizeof(file_data);
}

static void test_cold_restart(void)
{
 reset(0);
 high_final_readbacks=1;
 assert(!hg1_optics_set("start", NULL));
 assert(bosa_resets==2 && final_power_requests==2 && activation_calls==1);
 assert(firmware_requests==1 && firmware_releases==1);
 assert(hg1_opt.running && !hg1_opt.error && !bosa_cal_error && !luna_optical_init_error);

 assert(!hg1_optics_set("stop", NULL));
 high_final_readbacks=1;
 assert(!hg1_optics_set("start", NULL));
 assert(bosa_resets==4 && final_power_requests==4 && activation_calls==2);
 assert(firmware_requests==2 && firmware_releases==2);

 reset(0);
 high_final_readbacks=2;
 assert(hg1_optics_set("start", NULL)==-EIO);
 assert(bosa_resets==2 && final_power_requests==2 && !activation_calls);
 assert(firmware_requests==1 && firmware_releases==1);
 unsigned calls=bus.calls;
 assert(hg1_optics_set("start", NULL)==-EIO && bus.calls==calls);
 assert(!hg1_opt.running && power_level && disable_level && luna_upstream_closed());

 for (enum recovery_fault fault=RECOVERY_SETTER_ERROR; fault<RECOVERY_BUDGET_TIGHT; fault++) {
  reset(0);
  high_final_readbacks=1;
  recovery_fault=fault;
  assert(hg1_optics_set("start", NULL)==-EIO);
  assert(bosa_resets==1 && final_power_requests==1 && !activation_calls);
  assert(!hg1_opt.running && disable_level && luna_upstream_closed());
 }

 reset(0);
 high_final_readbacks=1;
 recovery_fault=RECOVERY_BUDGET_TIGHT;
 assert(hg1_optics_set("start", NULL)==-EIO);
 assert(bosa_resets==2 && final_power_requests==1 && !activation_calls);
 assert(hg1_opt.sequence.error==-ETIMEDOUT && hg1_opt.deadline==15000000000ULL);
 assert(hg1_opt.timeout_source==HG1_TIMEOUT_OPERATION && !hg1_opt.timeout_register);
 assert(!hg1_opt.running && hg1_opt.error==-EIO && bosa_cal_error==-EIO && luna_optical_init_error==-EIO);
 assert(power_level && disable_level && luna_upstream_closed());

 reset(0);
 tx_fault=TX_ADC_TIMEOUT_ONCE;
 assert(!hg1_optics_set("start", NULL));
 assert(bosa_resets==2 && initial_power_requests==2 && final_power_requests==1);
 assert(hg1_opt.running && !hg1_opt.error && activation_calls==1);
 assert(hg1_opt.deadline==15000000000ULL && !hg1_opt.tx_prepare_deadline);
 assert(firmware_requests==1 && firmware_releases==1);

 reset(0);
 tx_fault=TX_ADC_TIMEOUT_SHUTDOWN;
 assert(hg1_optics_set("start", NULL)==-ETIMEDOUT);
 assert(hg1_opt.timeout_source==HG1_TIMEOUT_TX_PREPARE && offload_error==-EBUSY);
 assert(bosa_resets==1 && !final_power_requests && !activation_calls);
 assert(power_level && disable_level && luna_upstream_closed());
}

static void test_adc_gate_wait(void)
{
 for (unsigned busy=1;busy<=30;busy++) {
  reset(0);gate_busy_remaining=busy;
  assert(!hg1_optics_set("start", NULL));
  assert(hg1_opt.running && activation_calls==1 && bosa_resets==1);
  assert(initial_power_requests==1 && final_power_requests==1 && event_reads==1);
  assert(gate_reads==busy+1 && gate_busy_polls==busy && gate_waits==busy);
  assert(!gate_commands && gate_sampling==10 && gate_interval_count==1);
  assert(gate_intervals[0]<500000000ULL && hg1_opt.deadline==15000000000ULL);
  assert(!hg1_opt.tx_prepare_deadline && !disable_level);
 }
 const unsigned boundary[]={38,39,48,49,50};
 for (unsigned i=0;i<ARRAY_SIZE(boundary);i++) {
  unsigned busy=boundary[i];
  reset(0);gate_busy_remaining=busy;
  assert(!hg1_optics_set("start", NULL));
  assert(hg1_opt.running && activation_calls==1 && final_power_requests==1);
  assert(bosa_resets==(busy==38?1:2) && gate_interval_count==bosa_resets);
  assert(gate_intervals[gate_interval_count-1]<500000000ULL);
  assert(firmware_requests==1 && firmware_releases==1);
  assert(hg1_opt.deadline==15000000000ULL);
 }
 reset(0);gate_stuck=true;
 assert(hg1_optics_set("start", NULL)==-ETIMEDOUT);
 assert(bosa_resets==2 && initial_power_requests==2 && !final_power_requests);
 assert(!activation_calls && !gate_commands && !gate_sampling && gate_interval_count==2);
 assert(gate_intervals[0]>=500000000ULL && gate_intervals[0]<=511000000ULL);
 assert(gate_intervals[1]>=500000000ULL && gate_intervals[1]<=511000000ULL);
 assert(hg1_opt.timeout_source==HG1_TIMEOUT_TX_PREPARE && !hg1_opt.timeout_register);
 assert(!hg1_opt.running && power_level && disable_level && luna_upstream_closed());
 unsigned calls=bus.calls;
 assert(hg1_optics_set("start", NULL)==-ETIMEDOUT && bus.calls==calls);
 reset(0);gate_stuck=gate_shutdown_error=true;
 assert(hg1_optics_set("start", NULL)==-ETIMEDOUT);
 assert(bosa_resets==1 && offload_error==-EBUSY && !activation_calls);
 assert(power_level && disable_level && luna_upstream_closed());

 for (unsigned fault=GATE_IO;fault<=GATE_BUDGET;fault++) {
  reset(0);gate_fault=fault;gate_busy_remaining=3;
  int expected=fault==GATE_IO?-EIO:fault==GATE_BUS_AGAIN?-EAGAIN:
               fault==GATE_GUARD?-EPERM:fault==GATE_STOP?-ESHUTDOWN:-ETIMEDOUT;
  assert(hg1_optics_set("start", NULL)==expected);
  assert(bosa_resets==1 && !activation_calls && !gate_sampling && !gate_commands);
  assert(!hg1_opt.running && power_level && disable_level && luna_upstream_closed());
  assert(gate_interval_count==1 && !hg1_opt.tx_prepare_deadline);
  if (fault==GATE_BUS_TIMEOUT)
   assert(hg1_opt.timeout_source==HG1_TIMEOUT_I2C_READ && hg1_opt.timeout_register==0x253);
  if (fault==GATE_BUDGET)
   assert(hg1_opt.timeout_source==HG1_TIMEOUT_OPERATION && !hg1_opt.timeout_register);
 }
 /* ERC readiness is a different EAGAIN, after a command write. It must
  * not enter the read-only gate loop, with or without preceding busy reads. */
 for (unsigned busy=0;busy<=3;busy++) {
  reset(0);file_data[1500]=1;gate_fault=GATE_ERC_PENDING;gate_busy_remaining=busy;
  assert(hg1_optics_set("start", NULL)==-EAGAIN);
  assert(gate_reads==busy+1 && gate_waits==busy && gate_commands==1);
  assert(!gate_sampling && bosa_resets==1 && !activation_calls);
  assert(!hg1_opt.running && power_level && disable_level && luna_upstream_closed());
 }
 /* The existing API remains a nonblocking one-shot call for other users. */
 reset(0);assert(!hg1_optics_set("start", NULL));
 bus.registers[0x253]|=0x10;
 calls=bus.calls;unsigned writes=bus.writes,waits=gate_waits;
 u32 value=0xa5a5a5a5;
 assert(hg1_seq_tx_power_refresh(&hg1_opt.sequence,hg1_opt.parameters,
                               sizeof(hg1_opt.parameters),&value)==-EAGAIN);
 assert(bus.calls==calls+1 && bus.writes==writes && gate_waits==waits);
 assert(value==0xa5a5a5a5 && !hg1_opt.sequence.error && !hg1_opt.map.error);
}

static void test_gate_cause_metadata(void)
{
 for (unsigned fault=0;fault<15;fault++) {
  reset(0);
  hg1_opt.deadline=15000000000ULL;
  hg1_opt.map.bus.read=hg1_optics_read;
  hg1_opt.map.bus.write=hg1_optics_write;
  hg1_opt.map.bus.delay_us=hg1_optics_delay;
  hg1_opt.sequence=(struct hg1_seq_startup){.map=&hg1_opt.map,
      .cold_configured=true,.vmpd_calibrated=true,.vmpd_value=2400};
  struct hg1_seq_startup *sequence=&hg1_opt.sequence;
  u32 value=0xa5a5a5a5,*out=&value;
  bool busy=true;
  size_t size=sizeof(file_data);
  switch (fault) {
  case 0: sequence=NULL; break;
  case 1: sequence->map=NULL; break;
  case 2: sequence->error=-EIO; break;
  case 3: sequence->cold_configured=false; break;
  case 4: sequence->vmpd_calibrated=false; break;
  case 5: out=NULL; break;
  case 6: file_data[1500]=2; break;
  case 7: size--; break;
  case 8: file_data[512]=132; break;
  case 9: bus.fail_at=1; break;
  case 10: hg1_opt.map.error=-EIO; break;
  case 11: file_data[1500]=1;bus.registers[0x31d]&=~4;break;
  case 12: sequence->vmpd_value=0; break;
  case 13: sequence->vmpd_value=0x8290b1; break;
  case 14:
   memcpy(bus.registers+0x314,bus.registers+0x30e,3);
   break;
  }
  int expected=fault==2 || fault==9 || fault==10?-EIO:fault==11?-EAGAIN:
               fault==12?-ENODATA:fault>=13?-ERANGE:-EINVAL;
  assert(hg1_seq_tx_power_try(sequence,file_data,size,out,&busy)==expected);
  assert(!busy && value==0xa5a5a5a5);
  if (fault<=8 || fault==10) assert(!bus.calls);
  if (fault==11) assert(bus.writes==1);
 }
}

int main(void) {
#ifdef HG1_OPTICS_TRACE_ONLY
 reset(0);assert(!hg1_optics_start_locked());return 0;
#else
 unsigned cold_calls,service_calls,faults=0;
 reset(0);assert(!hg1_optics_start_locked());cold_calls=bus.calls;
 assert(hg1_opt.running && hg1_opt.sequence.cold_configured && hg1_opt.sequence.post_cold_configured);
 assert(!power_level && !disable_level && activation_calls==1);
 assert(event_reads==1 && event_disable_level==0);
 assert(!generic_calibrations);
 assert(gpon_optical_work.pending && gpon_optical_work.delay == 0);
 assert(!hg1_optics_start_locked() && bus.calls==cold_calls && activation_calls==1);
 assert(hg1_optics_service_locked());
 assert(hg1_opt.running && hg1_opt.ddm_cycles==1 && hg1_optics_valid()==29);
 bus.elapsed+=4000000;jiffies+=4000;hg1_optics_service_locked();
 assert(hg1_opt.running && hg1_opt.ddm_cycles==2 && hg1_optics_valid()==31);
 struct seq_file output={0};unsigned calls=bus.calls;hg1_optics_show(&output,NULL);
 assert(bus.calls==calls);
#ifndef HG1_RUNTIME_MIPS
 assert(strstr(output.text,"\"running\":1") && strstr(output.text,"\"valid_channels\":31"));
#endif
 jiffies+=16000;assert(!hg1_optics_valid());
 assert(!hg1_optics_set("stop", NULL));
 assert(!hg1_opt.running && !luna_hg1_optics_ready && power_level && disable_level);
 assert(!gpon_optical_work.pending && hg1_optics_restart_allowed());
 calls = bus.calls;
 assert(!hg1_optics_service_locked() && bus.calls == calls);
 assert(!hg1_optics_start_locked() && activation_calls == 2 && bus.calls > calls);
 assert(gpon_optical_work.pending && gpon_optical_work.delay == 0);
 assert(!hg1_optics_stop_locked(0) && !gpon_optical_work.pending);
 test_cold_restart();
 test_adc_gate_wait();
 test_gate_cause_metadata();
 /* An isolated cold ADC sample may be empty without replaying calibration.
  * A wholly empty aggregate still stops before activation. */
 reset(0);cold_empty_mask=BIT(10);
 assert(!hg1_optics_start_locked());
 assert(hg1_opt.running && hg1_opt.sequence.vmpd_value==2280 && cold_sample_reads==20);
 assert(bosa_resets==1 && initial_power_requests==1 && activation_calls==1);
 assert(!hg1_optics_stop_locked(0));
 reset(0);cold_empty_mask=(1U<<20)-1;
 assert(hg1_optics_start_locked()==-ENODATA);
 assert(cold_sample_reads==20 && bosa_resets==1 && !activation_calls);
 assert(!hg1_opt.running && power_level && disable_level && luna_upstream_closed());
 calls=bus.calls;
 assert(hg1_optics_start_locked()==-ENODATA && bus.calls==calls);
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
  assert(!hg1_optics_valid() && !gpon_optical_work.pending);
  calls = bus.calls;
  assert(!hg1_optics_service_locked() && calls == bus.calls);
  faults++;
 }
 reset(0);fw.size--;assert(hg1_optics_start_locked()==-EINVAL && !bus.calls && !hg1_opt.attempted);
 reset(0);file_data[512]=132;assert(hg1_optics_start_locked()==-EINVAL && !bus.calls);
 reset(0);firmware_error=-ENOENT;assert(hg1_optics_start_locked()==-ENOENT && !bus.calls);
 reset(0);luna_hg1_identity_staged=false;assert(hg1_optics_start_locked()==-EAGAIN && !bus.calls);
 reset(0);bus.registers[0x394]=0;assert(hg1_optics_start_locked()==-ENODEV && !bus.writes && !activation_calls);
 reset(0);gpio_error=1;assert(hg1_optics_start_locked()==-EIO && !bus.calls);
 reset(0);activate_error=-EIO;assert(hg1_optics_start_locked()==-EIO && power_level && disable_level);
 static const int tx_errors[] = {
  [TX_DISABLE_SET]=-EIO, [TX_DISABLE_READ]=-EIO, [TX_ADC_GUARD]=-EPERM,
  [TX_ADC_TIMEOUT]=-ETIMEDOUT, [TX_POWER_WRITE]=-ENXIO, [TX_RESTORE_SET]=-EACCES,
  [TX_RESTORE_HIGH]=-EIO, [TX_REQUIESCE_HIGH]=-EIO, [TX_IDENTITY_GATE]=-EPERM,
  [TX_RELEASE_HIGH]=-EIO,
  [TX_RELEASE_GATE]=-EPERM, [TX_POWER_DIRECTION]=-EIO,
 };
 for (unsigned fault=TX_DISABLE_SET;fault<=TX_POWER_DIRECTION;fault++) {
  reset(0);tx_fault=fault;
  assert(hg1_optics_start_locked()==tx_errors[fault]);
  assert(!hg1_opt.running && !luna_activation_ready && !activation_calls);
  assert(power_level && disable_level && gpon_hold && !tx_process && !tx_gate);
  assert(tx_config==GPON_US_CFG_BEN_POLAR && !hg1_opt.tx_prepare_deadline);
  if (fault==TX_ADC_TIMEOUT)
   assert(disable_edges==4);
  else
   assert(disable_edges==(fault==TX_POWER_DIRECTION?0:2));
  if (fault==TX_DISABLE_SET || fault==TX_DISABLE_READ || fault==TX_POWER_DIRECTION)
   assert(!event_reads);
 }
 static const struct {
  enum tx_fault fault;
  enum hg1_optics_timeout_source source;
  unsigned int reg;
  unsigned int resets;
 } tx_timeouts[] = {
  {TX_ADC_TIMEOUT, HG1_TIMEOUT_TX_PREPARE, 0, 2},
  {TX_ADC_BUS_TIMEOUT, HG1_TIMEOUT_I2C_READ, 0x253, 1},
  {TX_EVENT_BUS_TIMEOUT, HG1_TIMEOUT_I2C_WRITE, 0x259, 1},
 };
 for (unsigned i=0;i<ARRAY_SIZE(tx_timeouts);i++) {
  reset(0);tx_fault=tx_timeouts[i].fault;
  assert(hg1_optics_start_locked()==-ETIMEDOUT);
  assert(hg1_opt.timeout_source==tx_timeouts[i].source);
  assert(hg1_opt.timeout_register==tx_timeouts[i].reg);
  assert(bosa_resets==tx_timeouts[i].resets);
  assert(!hg1_opt.running && !luna_activation_ready && !activation_calls);
  assert(!final_power_requests && power_level && disable_level && luna_upstream_closed());
 }
 reset(0);tx_fault=TX_EVENT_GATE;
 assert(hg1_optics_start_locked()==-EPERM && event_reads==1 && event_disable_level==0);
 assert(bus.registers[0x259]==0xff && !activation_calls && disable_edges==2);
 assert(power_level && disable_level && gpon_hold && !tx_gate && !hg1_opt.tx_prepare_deadline);
 reset(0);file_data[1500]=1;assert(!hg1_optics_start_locked());
 assert(luna_activation_ready && disable_edges==2 && !power_level && !disable_level);
 /* A high readback can clear when the identified RTL8290B is reset. */
 reset(0);power_level=1;initial_power_requires_reset=true;
 assert(!hg1_optics_start_locked());
 assert(initial_power_requests==1 && bosa_resets==1);
 assert(hg1_opt.sequence.post_cold_configured && activation_calls==1);
 reset(0);power_level=1;initial_power_requires_reset=true;bus.registers[0x394]=2;
 assert(hg1_optics_start_locked()==-ENODEV && initial_power_requests==1);
 assert(bus.reads==3 && !bus.writes && !bosa_resets && !activation_calls);
 assert(power_level && disable_level && !hg1_opt.initial_power_deadline);
 /* Delayed power must settle within the original request deadline. */
 reset(0);power_level=1;initial_power_delay_us=500000;
 assert(!hg1_optics_start_locked());
 assert(initial_power_requests==1 && hg1_opt.sequence.post_cold_configured && activation_calls==1);
 assert(bus.elapsed>=500000 && !initial_power_settles_at);
 /* The wait cannot proceed after the deadline or loss of the upstream gate. */
 reset(0);power_level=1;initial_power_delay_us=750000;
 assert(hg1_optics_start_locked()==-ETIMEDOUT && initial_power_requests==1);
 assert(hg1_opt.timeout_source==HG1_TIMEOUT_INITIAL_POWER && !hg1_opt.timeout_register);
 assert(bus.reads==4 && bus.writes==1 && bosa_resets==1);
 assert(!disable_edges && !luna_activation_ready && !activation_calls && !hg1_opt.initial_power_deadline);
 assert(power_level && disable_level && hg1_opt.error==-ETIMEDOUT);
 assert(!hg1_optics_set("stop", NULL) && hg1_opt.error==-ETIMEDOUT);
 offload_error=-EBUSY;
 assert(hg1_optics_set("stop", NULL)==-EBUSY && hg1_opt.error==-ETIMEDOUT);
 reset(0);power_level=1;initial_power_delay_us=500000;tx_fault=TX_INITIAL_POWER_GATE;
 assert(hg1_optics_start_locked()==-EPERM && initial_power_requests==1);
 assert(bus.reads==4 && bus.writes==1 && bosa_resets==1 && !activation_calls);
 assert(!tx_gate && power_level && disable_level && !hg1_opt.initial_power_deadline);
 reset(0);initial_power_error=-EACCES;
 assert(hg1_optics_start_locked()==-EACCES && initial_power_requests==1);
 assert(!bus.calls && !activation_calls && power_level && disable_level);
 /* Other boards still select their own existing optical backends. */
 reset(0);luna_hg1=false;gpon_hold=laser_off=skip_bosa=false;luna_nic_reset_pending=true;
 assert(luna_activate_locked(false)==-EBUSY && !generic_calibrations && !activation_calls);
 assert(!luna_activation_ready && disable_level);
 luna_nic_reset_pending=false;
 reset(0);luna_hg1=false;gpon_hold=laser_off=skip_bosa=false;
 assert(luna_activate_locked(false)==-ENODEV && generic_calibrations==1);
 assert(!activation_calls && !luna_activation_ready && disable_level);
 reset(0);luna_hg1=false;gpon_hold=laser_off=skip_bosa=false;
 optics_self_managed=true;assert(!luna_activate_locked(false));
 assert(!generic_calibrations && activation_calls==1);
 reset(0);luna_hg1=false;gpon_hold=laser_off=skip_bosa=false;
 generic_bosa=true;assert(luna_activate_locked(false)==-ENODEV);
 assert(!generic_calibrations && !activation_calls && disable_level);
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
#endif
}
