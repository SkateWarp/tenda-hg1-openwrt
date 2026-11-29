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
#define time_before(a,b) time_after((b),(a))
#define msecs_to_jiffies(x) ((unsigned long)(x))
#define jiffies_to_msecs(x) ((unsigned)(x))
#define pr_err(...) ((void)0)
#define pr_info(...) ((void)0)
#define timer_pending(timer) (*(timer))
#define module_param_cb(...)
#define module_param(...)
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
static unsigned rx_bus_delay_us;
#ifdef HG1_TEST_DDMI_TIMING
static unsigned fast_temperature_calls;
static bool fast_temperature_timeout;
#endif
static void account_rx_bus_delay(void)
{
 if (rx_bus_delay_us) {
  bus.elapsed += rx_bus_delay_us;
  jiffies = (unsigned long)(bus.elapsed / 1000);
 }
}
static unsigned cold_sample_reads, cold_empty_mask;
static unsigned gate_reads, gate_busy_remaining, gate_busy_polls, gate_waits;
static unsigned gate_commands, gate_sampling, gate_interval_count;
static bool gate_stuck, gate_last_busy, gate_shutdown_error;
static u64 gate_low_at, gate_intervals[8];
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
static int injected_error, retire_error;
static unsigned retire_calls, mib_reinits, registration_requests;
static struct { bool requested; } luna_ploam;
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
/* Isolated mock boundaries; elapsed time can advance with no I2C errno. */
static unsigned inject_wakeup, inject_read, injected_wakes, injected_reads;
enum ddmi_injection { DDMI_NO_FAULT, DDMI_REF_STUCK, DDMI_BUS_TIMEOUT, DDMI_PUBLISH_GAP, DDMI_SHUTDOWN, DDMI_SUPPLY_GAP };
static enum ddmi_injection ddmi_injection;
static void usleep_range(unsigned low,unsigned high) {
 if (inject_wakeup && low == 10000) {
  bus.elapsed+=inject_wakeup;
  inject_wakeup=0;
  injected_wakes++;
  if (ddmi_injection==DDMI_SHUTDOWN) luna_stopping=true;
 }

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
 if (inject_read) {
  bus.elapsed+=inject_read;
  jiffies=(unsigned long)(bus.elapsed/1000);
  injected_reads++;
 }
 account_rx_bus_delay();
 if (r) return injected_error;
 if (injected_wakes && ddmi_injection==DDMI_REF_STUCK && reg==0x24a) v &= ~2u;
 if (injected_wakes && ddmi_injection==DDMI_BUS_TIMEOUT) return -ETIMEDOUT;
 if (rx_bus_delay_us && reg >= 0x30e && reg <= 0x310) {
  unsigned select = bus.registers[0x212] & ~8u;
  unsigned code = select == 0x82 ? 0x21000 : select == 0xc2 ? 0x23000 : 0x25000;
  v = code >> (8 * (0x310 - reg));
 }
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
#ifdef HG1_TEST_DDMI_TIMING
#ifdef HG1_TEST_DDMI_RATES
static int bosa_i2c_read_hg1_temperature(unsigned reg, unsigned khz)
#else
static int bosa_i2c_read_hg1_temperature(unsigned reg)
#endif
{
#ifndef HG1_TEST_DDMI_RATES
 unsigned khz = 100;
#endif
 assert(reg >= 0x302 && reg <= 0x304);
 assert(khz == 100 || khz == 400 || khz == 1000 || khz == 1008);
 fast_temperature_calls++;
 if (fast_temperature_timeout) return -ETIMEDOUT;
 int ret = bosa_read_reg(reg);
 if (rx_bus_delay_us) {
  bus.elapsed -= rx_bus_delay_us - rx_bus_delay_us * 50 / khz;
  jiffies = (unsigned long)(bus.elapsed / 1000);
 }
 return ret;
}

#endif

static int bosa_write_reg(unsigned reg,u8 value) {
 if (ddmi_injection==DDMI_SUPPLY_GAP && reg==0x225) inject_wakeup=8000000;
 if (ddmi_injection==DDMI_PUBLISH_GAP && reg>=0x160 && reg<0x16a) {
  bus.elapsed+=8100000;
  jiffies=(unsigned long)(bus.elapsed/1000);
  ddmi_injection=DDMI_NO_FAULT;
 }
 account_rx_bus_delay();
 trace('W',reg,value);
 if (!disable_level) {
  assert(!gate_last_busy);
  if (reg==0x24d && value==0xb0) gate_commands++;
 }
 if(reg==0x259 && disable_level==0 && tx_fault==TX_EVENT_BUS_TIMEOUT)
  return -ETIMEDOUT;
 int rc=memory_write(&bus,reg,value);
 if (rc) return injected_error;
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
  assert(gate_interval_count<sizeof(gate_intervals)/sizeof(gate_intervals[0]));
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
static u64 optical_deadline_us(void);
static unsigned recovery_fault_after_final;
static bool luna_dis_inhibit, luna_dis_pin_pending, clear_during_rx, deny_on_release;
static int luna_gpio_drive(int pin,bool level,const char *what) {
 if (clear_during_rx && !strcmp(what,"TX_DISABLE receive-only"))
  luna_dis_inhibit=false;
 if (deny_on_release && !strcmp(what,"TX_DISABLE release")) {
  luna_dis_inhibit=luna_dis_pin_pending=true;disable_level=1;
  return -EPERM;
 }
 if(gpio_error) return -EIO;
 if(pin==laser_tx_pwr) {
  if(!level && power_level && disable_level) return -EIO;
  if(level) initial_power_settles_at=0;
  power_level=level;
  power_output=true;
  if(level && tx_fault==TX_ADC_TIMEOUT_SHUTDOWN) offload_error=-EBUSY;
  if(level && gate_shutdown_error && gate_busy_polls) offload_error=-EBUSY;
  if (level && final_power_requests==recovery_fault_after_final+1) {
   switch (recovery_fault) {
   case RECOVERY_STOP_OFFLOAD: offload_error=-EBUSY; break;
   case RECOVERY_POWER_LOW: power_level=0; break;
   case RECOVERY_TIMER_PENDING: gpon_fsm_timer=true; break;
   case RECOVERY_EXPIRED: bus.elapsed=15000000; break;
   case RECOVERY_BUDGET_TIGHT:
    if (bus.elapsed<optical_deadline_us()-1000) bus.elapsed=optical_deadline_us()-1000;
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
static int luna_data_retire(void) {
 assert(!luna_activation_ready && !gpon_fsm_timer && !tx_gate && !tx_process);
 retire_calls++;return retire_error;
}
static void luna_omci_identity_reset(const u8 sn[8]) {
 assert(sn==gpon_sn_bytes && retire_calls && !retire_error);
 assert(!luna_activation_ready && !gpon_fsm_timer);mib_reinits++;
}
static void gpon_ploam_set_sn(void *o,const u8 sn[8]) {
 assert(o==&luna_ploam && sn==gpon_sn_bytes && mib_reinits);
 luna_ploam.requested=true;registration_requests++;
}
static void gpon_apply_identity_change(void) {
 assert(tx_config==GPON_US_CFG_BEN_POLAR && !tx_process && !tx_gate);
 if(tx_fault==TX_IDENTITY_GATE) tx_gate=1;
 if(luna_ploam.requested) { gpon_fsm_state=1;luna_ploam.requested=false; }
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
static inline void gpon_set_us_start(bool enable)
{
    gpon_wr(GPON_GTC_US_WRITE_PROTECT, GPON_US_WP_UNLOCK);
    gpon_field(GPON_GTC_US_PROC_MODE, 0, 0, enable);
    gpon_wr(GPON_GTC_US_WRITE_PROTECT, GPON_US_WP_LOCK);
}

#define GPON_O5_OPERATION 5
static int luna_health_los;
static unsigned admin_emergency, admin_retire_calls;
static bool luna_loss_held, luna_loss_fault, luna_admin_drain_watch;
static int luna_admin_retire_closed;
static u32 luna_loss_levels(void) { return 0; }
static struct { const char *phase, *wait; int error; } luna_admin_retire;
static int luna_quiesce_begin_mode_locked(bool *drain)
{
    unsigned pbuf = tx_gate;
    *drain = *drain && admin_emergency && pbuf;
    int rc = luna_quiesce_begin_locked();
    if (*drain)
        tx_gate = pbuf; /* Simulate retaining an already enabled PBUF. */
    return rc;
}
static bool luna_gtc_upstream_closed(void)
{
    return tx_config == GPON_US_CFG_BEN_POLAR && !tx_process;
}
static void luna_pbuf_field(unsigned bit, unsigned value)
{
    assert(!bit && !value);
    tx_gate = 0;
}
static int luna_data_retire_stage(const char **phase, const char **wait)
{
    assert(admin_emergency && disable_level && power_level && !tx_process && tx_gate);
    assert(!luna_activation_ready && tx_config == GPON_US_CFG_BEN_POLAR);
    admin_retire_calls++;
    /* An optical emergency arrives after the orderly command was submitted. */
    luna_dis_inhibit = luna_dis_pin_pending = true;
    if (admin_emergency == 2) {
        *phase = "queue-drain-data";
        *wait = "post-submit";
        return -ETIMEDOUT;
    }
    return 0;
}
static unsigned dis_rx_starts;
static void luna_dis_rx_begin(void) { dis_rx_starts++; }
static int luna_dis_release_pin(void)
{
 if (luna_dis_inhibit) return -EPERM;
 if (gpon_hold) return gpiod_set_raw_value(laser_tx_dis,false);
 return luna_gpio_drive(laser_tx_dis,false,"TX_DISABLE release");
}
static bool luna_dis_tx_verified(void)
{
 if (luna_dis_inhibit || disable_level) return false;
 luna_dis_pin_pending=false;
 return true;
}
#include "luna_activation.inc"
#include "luna_hg1_optics.inc"
static u64 optical_deadline_us(void) { return hg1_opt.deadline/1000; }
#ifdef HG1_OPTICAL_RECOVERY
/* Execute the actual shared worker. Its other optical backends are outside
 * this fixture; attempting one is a failure rather than an emulated device. */
struct work_struct { int unused; };
static u32 gpon_o5_entry_tick;
static int luna_laser_restrobe_owed,laser_bias,laser_mod,apc_offk_armed,apc_offk_latched;
static bool optical_poll,bosa_cal_ready;
static int anig_rx_level,anig_tx_level;
#define IS_ENABLED(x) (x)
#define xchg(p,v) (*(p))
#define BOSA_REG_W77 (assert(0),0)
#define BOSA_REG_R29 (assert(0),0)
#define BOSA_W77_BIAS_MAX_EN 0
#define BOSA_W77_MOD_MAX_EN 0
#define BOSA_W77_MOD_MAX_LOADIN 0
#define BOSA_W(n) (assert(0),0)
#define luna_laser_dac_apply() assert(0)
#define bosa_laser_maint() assert(0)
#define bosa_set_bit(...) assert(0)
#define luna_log(...) ((void)0)
#define gpon_optical_cache_poll() (assert(0),false)
#define luna_selftest_owed() false
#define luna_optic_read_now() assert(0)
#define luna_selftest_hand_over(p) ((void)(p))
#include "optical_worker.inc"
#endif
static void reset(unsigned fail) {
 luna_loss_fault=luna_dis_inhibit=luna_dis_pin_pending=false;
 clear_during_rx=deny_on_release=false;dis_rx_starts=0;
#ifdef HG1_OPTICAL_RECOVERY
 memset(&hg1_recovery,0,sizeof(hg1_recovery));
#endif
 injected_error=-EIO;retire_error=0;retire_calls=mib_reinits=registration_requests=0;
 luna_ploam.requested=false;
 luna_nic_reset_pending=false;
 memset(&hg1_opt,0,sizeof(hg1_opt));memset(file_data,0,sizeof(file_data));
 memory_setup(&bus,fail,0);memset(capture,0,sizeof(capture));
 file_data[512]=133;file_data[264]=0x9c;file_data[265]=0x40;file_data[1440]=1;file_data[1356]=0x20;
 luna_hg1=luna_driver_ready=luna_hg1_rx_staged=luna_hg1_identity_staged=true;
 luna_stopping=luna_hg1_optics_ready=false;bosa_laser_up=0;gpon_hold=laser_off=skip_bosa=true;
 luna_activation_ready=false; luna_ploam_cfg_live.hold=true;gpon_sn_bytes[0]=1;
 tx_config=GPON_US_CFG_BEN_POLAR;tx_process=tx_gate=0;
 pad_select=BIT(0)|BIT(13);pad_mode=0x01024040;disable_edges=0;tx_fault=TX_OK;
 event_reads=cold_sample_reads=cold_empty_mask=0;event_disable_level=-1;
 rx_bus_delay_us=0;
#ifdef HG1_TEST_DDMI_TIMING
 fast_temperature_calls=0;
 hg1_ddmi_fast_reads=hg1_ddmi_fast_failed=fast_temperature_timeout=false;
#ifdef HG1_TEST_DDMI_RATES
 hg1_ddmi_i2c_khz=100;
#endif
#endif
 gate_reads=gate_busy_remaining=gate_busy_polls=gate_waits=0;
 gate_commands=gate_sampling=gate_interval_count=0;
 gate_stuck=gate_last_busy=gate_shutdown_error=false;
 gate_fault=GATE_OK;gate_low_at=0;memset(gate_intervals,0,sizeof(gate_intervals));
 initial_power_requests=initial_power_delay_us=bosa_resets=0;
 final_power_requests=high_final_readbacks=firmware_requests=firmware_releases=0;
 recovery_fault=RECOVERY_OK;recovery_fault_after_final=0;gpon_fsm_timer=false;
 initial_power_settles_at=0;initial_power_error=0;
 initial_power_requires_reset=false;
 power_output=generic_bosa=optics_self_managed=false;generic_calibrations=0;
 gpon_fsm_state=1;power_level=0;disable_level=1;activation_calls=activate_error=gpio_error=firmware_error=0;
 offload_error=0;
 gpon_optical_work = (struct delayed_work){};
 hg1_optics_worker_runs = 0;
 jiffies=0;capture_writes=omci_publications=0;fw.size=sizeof(file_data);
}
static void start_slow_signal(void)
{
 reset(0);
 assert(!hg1_optics_start_locked());
 bus.registers[0x31d] = 0x43; /* FSU stays pending. */
 bus.registers[0x383] = 4;
 bus.registers[0x25e] = 0; /* Signal selects the sixty-sample path. */
 bus.registers[0x305] = 3; /* Nonzero ADC reference. */
 bus.registers[0x306] = bus.registers[0x307] = 0;
 bus.registers[0x314] = bus.registers[0x315] = bus.registers[0x316] = 0;
 rx_bus_delay_us = 3500;
}

static void test_rx_with_fibre(void)
{
 struct hg1_seq_ddmi_result whole;
 unsigned polls = 0;
 u64 before;

 start_slow_signal();
 hg1_opt.deadline = ktime_get_ns() + 60000000000ULL;
 before = bus.elapsed;
 assert(!hg1_seq_ddmi_cycle(&hg1_opt.sequence, file_data, sizeof(file_data), &whole));
 assert(whole.rx_power && bus.elapsed-before > 8000000);

 start_slow_signal();
 while (!hg1_opt.ddm_cycles && polls < 20) {
  before = bus.elapsed;
  assert(hg1_optics_service_locked());
  assert(hg1_opt.running && luna_activation_ready && !hg1_opt.error);
#ifndef HG1_RUNTIME_MIPS
  fprintf(stderr,"RX poll %u took %u us, samples %u\n",polls+1,
          (unsigned)(bus.elapsed-before),hg1_opt.ddmi.rx.count);
#endif
  assert(bus.elapsed-before < 8000000);
  polls++;
  if (!hg1_opt.ddm_cycles)
   assert(hg1_opt.ddmi.rx.count == polls * HG1_DDMI_RX_PER_POLL && !hg1_optics_valid());
  bus.elapsed += 50000;
  jiffies = (unsigned long)(bus.elapsed / 1000);
 }
 assert(polls == 15 && hg1_opt.event_cycles > 5 && hg1_opt.ddm_cycles == 1);
 assert(hg1_opt.sample.rx_power == whole.rx_power && hg1_opt.sample.tx_power == whole.tx_power);
 assert(!hg1_opt.ddmi.active && hg1_opt.sequence.ddmi_phase == 1 && hg1_opt.sequence.fsu_pending);
 assert(!hg1_optics_stop_locked(0));

 start_slow_signal();
 assert(hg1_optics_service_locked() && hg1_opt.ddmi.rx.count == HG1_DDMI_RX_PER_POLL);
 bus.registers[0x383] = 0; /* Current LOS ends the incomplete window. */
 assert(hg1_optics_service_locked() && hg1_opt.ddm_cycles == 1);
 assert(!hg1_opt.sample.rx_power && !hg1_opt.ddmi.active && !hg1_opt.ddmi.rx.count);
 assert(hg1_opt.running && !hg1_opt.error);

 start_slow_signal();
 assert(hg1_optics_service_locked() && hg1_opt.ddmi.active);
 assert(!hg1_optics_stop_locked(0));
 assert(!hg1_opt.ddmi.active && !hg1_opt.ddmi.rx.count && power_level && disable_level);

 start_slow_signal();
 assert(hg1_optics_service_locked() && hg1_opt.ddmi.active);
 bus.elapsed += (u64)HG1_DDMI_WINDOW_MS * 1000;
 jiffies = (unsigned long)(bus.elapsed / 1000);
 assert(hg1_optics_service_locked() && hg1_opt.ddmi.rx.count == HG1_DDMI_RX_PER_POLL);
 assert(!hg1_opt.ddm_cycles && !hg1_opt.error);
#ifndef HG1_RUNTIME_MIPS
 puts("RX signal fixture passed in fifteen polls with the same sixty-sample result.");
#endif
}

#ifdef HG1_TEST_DDMI_TIMING
static void test_ddmi_i2c_timing(void)
{
 u64 duration[2], worst_poll[2], temperature_time[2];
 u32 power[2];
 unsigned polls[2];

 for (unsigned speed = 0; speed < 2; speed++) {
  start_slow_signal();
  hg1_ddmi_fast_reads = speed;
  const u64 before = bus.elapsed;
  worst_poll[speed] = 0;
  for (polls[speed] = 0; !hg1_opt.ddm_cycles && polls[speed] < 20; polls[speed]++) {
   assert(hg1_optics_service_locked() && hg1_opt.running && !hg1_opt.error);
   if (hg1_opt.ddmi_poll_ns > worst_poll[speed]) worst_poll[speed] = hg1_opt.ddmi_poll_ns;
   bus.elapsed += 50000;
   jiffies = (unsigned long)(bus.elapsed / 1000);
  }
  duration[speed] = bus.elapsed - before;
  power[speed] = hg1_opt.sample.rx_power;
  temperature_time[speed] = hg1_opt.ddmi_temperature_ns;
  assert(hg1_opt.ddmi_temperature_reads >= 60 * 28);
  assert(hg1_opt.ddmi_fast_reads == (speed ? hg1_opt.ddmi_temperature_reads : 0));
  assert(hg1_opt.ddm_cycles == 1 && !hg1_opt.ddmi_polling);
  assert(!hg1_optics_stop_locked(0));
 }
 assert(polls[0] == 15 && polls[1] == 15 && power[0] == power[1] && power[0]);
 assert(duration[1] < duration[0] && worst_poll[1] < worst_poll[0]);
 assert(temperature_time[1] < temperature_time[0]);

#ifdef HG1_TEST_DDMI_RATES
 const unsigned rates[] = {400, 1000, 1008};
 u64 previous_elapsed = duration[1];
 for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
  start_slow_signal();
  hg1_ddmi_fast_reads = true;
  hg1_ddmi_i2c_khz = rates[i];
  assert(hg1_ddmi_clock_khz() == rates[i]);
  const u64 started = bus.elapsed;
  for (unsigned j = 0; j < 15; j++) {
   assert(hg1_optics_service_locked() && hg1_opt.running && !hg1_opt.error);
   bus.elapsed += 50000;
   jiffies = (unsigned long)(bus.elapsed / 1000);
  }
  assert(hg1_opt.ddm_cycles == 1 && hg1_opt.sample.rx_power == power[0]);
  assert(fast_temperature_calls == hg1_opt.ddmi_temperature_reads);
  const u64 elapsed = bus.elapsed - started;
  assert(elapsed <= previous_elapsed);
  previous_elapsed = elapsed;
#ifndef HG1_RUNTIME_MIPS
  printf("DDMI %u kHz model: %llu us with the same RX result.\n",
         rates[i], (unsigned long long)elapsed);
#endif
  assert(!hg1_optics_stop_locked(0));
 }
#endif

 start_slow_signal();
 hg1_ddmi_fast_reads = fast_temperature_timeout = true;
#ifdef HG1_TEST_DDMI_RATES
 hg1_ddmi_i2c_khz = 1008;
#endif
 assert(!hg1_optics_service_locked());
#ifdef HG1_TEST_DDMI_RATES
 assert(hg1_ddmi_clock_khz() == 1008);
#endif
 assert(hg1_opt.error == -ETIMEDOUT && hg1_opt.timeout_source == HG1_TIMEOUT_I2C_READ);
 assert(hg1_ddmi_fast_failed && fast_temperature_calls == 1 && !hg1_opt.ddmi_polling);
 assert(!hg1_opt.running && !hg1_optics_valid() && power_level && disable_level);
 reset(0);
 hg1_ddmi_fast_reads = hg1_ddmi_fast_failed = true;
 assert(!hg1_optics_start_locked() && hg1_optics_service_locked());
 assert(hg1_opt.ddm_cycles == 1 && !fast_temperature_calls && hg1_optics_valid());
#ifdef HG1_TEST_DDMI_RATES

 reset(0);
 hg1_ddmi_fast_reads = hg1_ddmi_fast_failed = true;
 hg1_ddmi_i2c_khz = 1008;
 assert(!hg1_optics_start_locked() && hg1_optics_service_locked());
 assert(hg1_opt.ddm_cycles == 1 && fast_temperature_calls && hg1_optics_valid());
 assert(hg1_ddmi_clock_khz() == 1008 && hg1_ddmi_fast_failed);
#endif
#ifndef HG1_RUNTIME_MIPS
 printf("DDMI clock A/B: elapsed %llu -> %llu us, max poll %llu -> %llu us, same RX.\n",
        (unsigned long long)duration[0], (unsigned long long)duration[1],
        (unsigned long long)(worst_poll[0] / 1000), (unsigned long long)(worst_poll[1] / 1000));
#endif
}

#endif

/* A transient callback EAGAIN is distinct from a non-poisoning ADC/ERC wait. */
static void test_runtime_again(void)
{
 for(unsigned fsu=0;fsu<2;fsu++) {
  reset(0);assert(!hg1_optics_start_locked());assert(hg1_optics_service_locked());
  hg1_opt.next_event=hg1_opt.next_bandwidth=jiffies+50000;
  hg1_opt.next_ddm=fsu?jiffies+50000:jiffies;
  hg1_opt.sequence.fsu_pending=fsu;hg1_opt.next_fsu=jiffies;
  injected_error=-EAGAIN;bus.fail_at=bus.calls+1;
  assert(!hg1_optics_service_locked());
  assert(hg1_opt.sequence.error==-EAGAIN && hg1_opt.error==-EAGAIN && !hg1_opt.running);
  assert(!hg1_optics_valid() && power_level && disable_level);
 }
}
#ifdef HG1_OPTICAL_RECOVERY
static bool runtime_fault(int error)
{
 hg1_opt.next_event=hg1_opt.next_bandwidth=hg1_opt.next_fsu=jiffies+50000;
 hg1_opt.next_ddm=jiffies;hg1_opt.sequence.fsu_pending=false;
 injected_error=error;bus.fail_at=bus.calls+1;
 return hg1_optics_service_locked();
}
static void recovery_due(void)
{
 bus.elapsed+=5000000;jiffies=(unsigned long)(bus.elapsed/1000);
}
static void test_runtime_recovery(void)
{
 const int errors[]={-EIO,-ENXIO,-EBUSY,-EAGAIN,-ETIMEDOUT};
 unsigned scenarios=0;
 for(unsigned applied=0;applied<2;applied++) for(unsigned i=0;i<5;i++) {
  reset(0);assert(!hg1_optics_start_locked());assert(hg1_optics_service_locked());
  assert(!hg1_optics_set("automatic",NULL));bus.scenario=applied?4:0;
  assert(runtime_fault(errors[i]));
  assert(!hg1_opt.running && hg1_recovery.pending && hg1_opt.error==errors[i]);
  assert(!hg1_optics_valid() && hg1_recovery.first_error==errors[i]);
  unsigned calls=bus.calls,resets=bosa_resets;
  bus.elapsed+=4000000;jiffies=(unsigned long)(bus.elapsed/1000);
  assert(hg1_optics_service_locked() && bus.calls==calls && bosa_resets==resets);
  bus.elapsed+=1000000;jiffies=(unsigned long)(bus.elapsed/1000);
  assert(hg1_optics_service_locked() && hg1_opt.running && !hg1_opt.error);
  assert(bosa_resets==resets+1 && activation_calls==2 && retire_calls==1);
  assert(mib_reinits==1 && registration_requests==1 && gpon_fsm_state==1);
  assert(!hg1_recovery.pending && hg1_recovery.successes==1 && hg1_recovery.attempts==1);
  assert(hg1_recovery.first_error==errors[i] && hg1_recovery.automatic_attempts==1);
  assert(!hg1_optics_valid());scenarios++;
 }
 /* Success and policy reload cannot erase a rolling automatic rate budget. */
 reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
 for(unsigned i=0;i<3;i++) {
  bool pending=runtime_fault(-EIO);
  assert(pending==(i<2));
  if(i<2) { recovery_due();assert(hg1_optics_service_locked() && hg1_opt.running); }
 }
 assert(hg1_recovery.state==HG1_RECOVERY_EXHAUSTED && !hg1_recovery.pending);
 assert(hg1_recovery.automatic_attempts==2 && hg1_recovery.successes==2);
 assert(!hg1_optics_set("manual",NULL) && !hg1_optics_set("automatic",NULL));
 assert(!hg1_optics_recovery_remaining_locked(ktime_get_ns()));
 assert(!hg1_optics_set("recover",NULL) && hg1_opt.running);
 assert(hg1_recovery.successes==3 && hg1_recovery.automatic_attempts==2);scenarios++;
 bus.elapsed+=601000000;jiffies=(unsigned long)(bus.elapsed/1000);
 assert(hg1_optics_recovery_remaining_locked(ktime_get_ns())==2);
 assert(runtime_fault(-EIO));recovery_due();assert(hg1_optics_service_locked());
 assert(hg1_recovery.automatic_attempts==3 && hg1_recovery.successes==4);scenarios++;
 for(unsigned reason=0;reason<8;reason++) {
  reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
  assert(runtime_fault(-EIO));unsigned calls=bus.calls,resets=bosa_resets;
  if(reason==0) firmware_error=-ENOENT;
  if(reason==1) fw.size--;
  if(reason==2) file_data[768]^=1;
  if(reason==3) retire_error=-EAGAIN;
  if(reason==4) luna_nic_reset_pending=true;
  if(reason==5) luna_hg1_identity_staged=false;
  if(reason==6) offload_error=-EBUSY;
  if(reason==7) hg1_optics_config_changed_locked();
  recovery_due();assert(!hg1_optics_service_locked());
  assert(bus.calls==calls && bosa_resets==resets && !hg1_opt.running && hg1_opt.error==-EIO);
  assert(!hg1_recovery.pending && !hg1_recovery.attempts && !hg1_recovery.successes);
  assert(!mib_reinits && !registration_requests && hg1_recovery.first_error==-EIO);scenarios++;
 }
 for(unsigned stop=0;stop<2;stop++) {
  reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
  assert(runtime_fault(-EIO));unsigned calls=bus.calls;
  assert(!hg1_optics_set(stop?"stop":"manual",NULL));recovery_due();
  assert(!hg1_optics_service_locked() && bus.calls==calls && !hg1_recovery.pending);
  assert(!hg1_recovery.attempts && !hg1_opt.running);scenarios++;
 }
 reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
 assert(runtime_fault(-EIO));unsigned calls=bus.calls;
 bus.fail_at=bus.calls+1;injected_error=-EIO;recovery_due();
 assert(!hg1_optics_service_locked() && !hg1_opt.running && hg1_opt.error==-EIO);
 assert(hg1_recovery.attempts==1 && !hg1_recovery.pending && !hg1_recovery.successes);
 calls=bus.calls;recovery_due();assert(!hg1_optics_service_locked() && bus.calls==calls);scenarios++;
 /* A failed shutdown never arms automatic recovery. Manual recovery may
  * reassert shutdown, but no BOSA I/O is allowed until it succeeds. */
 reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
 offload_error=-EBUSY;assert(!runtime_fault(-EIO));
 assert(hg1_recovery.stop_error==-EBUSY && !hg1_recovery.pending);
 assert(hg1_optics_recovery_allowed_locked());calls=bus.calls;
 assert(hg1_optics_set("recover",NULL)==-EBUSY);
 assert(bus.calls==calls && !hg1_recovery.attempts && !hg1_opt.running);
 assert(!mib_reinits && !registration_requests && hg1_opt.error==-EIO);
 offload_error=0;assert(!hg1_optics_set("recover",NULL));
 assert(!hg1_recovery.stop_error && hg1_opt.running && hg1_recovery.successes==1);
 assert(!hg1_recovery.automatic_attempts && hg1_recovery.first_error==-EIO);scenarios++;
 /* Calibration-class faults are never made automatically retryable by errno alone. */
 reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
 hg1_opt.sequence.vmpd_value=0;
 hg1_opt.next_event=hg1_opt.next_bandwidth=jiffies+50000;
 hg1_opt.sequence.fsu_pending=false;hg1_opt.next_ddm=jiffies;
 assert(!hg1_optics_service_locked() && hg1_opt.error==-ENODATA && !hg1_recovery.pending);
 assert(!hg1_recovery.attempts);scenarios++;
 /* Confirm a failed WRITE has its own I2C timeout cause and is recoverable. */
 for(unsigned i=0;i<5;i++) {
  reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
  bus.registers[0x384]=1;injected_error=errors[i];bus.fail_at=bus.calls+5;
  assert(hg1_optics_service_locked() && hg1_recovery.pending && hg1_opt.error==errors[i]);
  if(errors[i]==-ETIMEDOUT) assert(hg1_opt.timeout_source==HG1_TIMEOUT_I2C_WRITE);
  recovery_due();assert(hg1_optics_service_locked() && hg1_opt.running);scenarios++;
 }
 reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
 assert(runtime_fault(-ENXIO));injected_error=-EIO;bus.fail_at=bus.calls+1;
 recovery_due();assert(!hg1_optics_service_locked());
 assert(hg1_recovery.first_error==-ENXIO && hg1_recovery.last_result==-EIO && hg1_opt.error==-EIO);
 assert(!hg1_recovery.pending);scenarios++;
 /* An FSU owner deadline is not a low-level bus timeout. */
 reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
 bus.registers[0x31d]=0;gpon_fsm_state=5;assert(hg1_optics_service_locked());
 bus.elapsed+=31000000;jiffies=(unsigned long)(bus.elapsed/1000);
 assert(!hg1_optics_service_locked() && hg1_opt.error==-ETIMEDOUT);
 assert(hg1_opt.timeout_source==HG1_TIMEOUT_FSU && !hg1_recovery.pending && !hg1_recovery.attempts);
 assert(!hg1_optics_set("recover",NULL) && hg1_opt.running);scenarios++;
 /* Recover after each runtime byte operation, including a failed write that
  * reached the modeled device before returning its error. */
 reset(0);assert(!hg1_optics_start_locked());gpon_fsm_state=5;
 unsigned before=bus.calls;assert(hg1_optics_service_locked());
 unsigned runtime_calls=bus.calls-before;
 for(unsigned applied=0;applied<2;applied++) for(unsigned i=1;i<=runtime_calls;i++) {
  reset(0);assert(!hg1_optics_start_locked());gpon_fsm_state=5;
  assert(!hg1_optics_set("automatic",NULL));
  bus.scenario=applied?4:0;before=bus.calls;bus.fail_at=before+i;
  assert(hg1_optics_service_locked() && hg1_recovery.pending && !hg1_opt.running);
  assert(bus.calls==before+i && hg1_opt.error==-EIO && !hg1_optics_valid());
  unsigned resets=bosa_resets;recovery_due();
  assert(hg1_optics_service_locked() && hg1_opt.running && !hg1_opt.error);
  assert(bosa_resets==resets+1 && registration_requests==1 && gpon_fsm_state==1);
  assert(hg1_recovery.attempts==1 && hg1_recovery.successes==1 && !hg1_recovery.pending);
  assert(!hg1_optics_valid());scenarios++;
 }
 /* A failed recovery is not scheduled again, at every byte of the fresh
  * cold attempt, regardless of whether its failed write was applied. */
 reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
 assert(runtime_fault(-EIO));before=bus.calls;recovery_due();
 assert(hg1_optics_service_locked());unsigned cold_recovery_calls=bus.calls-before;
 for(unsigned applied=0;applied<2;applied++) for(unsigned i=1;i<=cold_recovery_calls;i++) {
  reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
  assert(runtime_fault(-EIO));bus.scenario=applied?4:0;before=bus.calls;bus.fail_at=before+i;
  recovery_due();assert(!hg1_optics_service_locked());
  assert(!hg1_opt.running && hg1_opt.error==-EIO && bus.calls==before+i);
  assert(power_level && disable_level && !hg1_optics_valid() && !hg1_recovery.pending);
  assert(hg1_recovery.attempts==1 && !hg1_recovery.successes && hg1_recovery.first_error==-EIO);
  before=bus.calls;recovery_due();assert(!hg1_optics_service_locked() && before==bus.calls);
  scenarios++;
 }
#ifdef HG1_RUNTIME_MIPS
 puts("Optical recovery on big-endian MIPS: PASS; full cold reset, immutable file, rate history, and cancellation.");
#else
 printf("Optical recovery scenarios: %u; modeled full cold reset, immutable file, rate history, and cancellation.\n",scenarios);
#endif
}
static void test_recovery_worker(void)
{
 reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
 hg1_opt.next_event=hg1_opt.next_bandwidth=hg1_opt.next_fsu=jiffies+50000;
 hg1_opt.next_ddm=jiffies;hg1_opt.sequence.fsu_pending=false;
 bus.fail_at=bus.calls+1;gpon_optical_work.pending=false;
 gpon_optical_work_fn(NULL);
 assert(hg1_recovery.pending && !hg1_opt.running && gpon_optical_work.pending);
 assert(gpon_optical_work.delay==50);
 unsigned calls=bus.calls;assert(!hg1_optics_set("stop",NULL));
 recovery_due();gpon_optical_work_fn(NULL);
 assert(!gpon_optical_work.pending && !hg1_recovery.pending && calls==bus.calls);
 reset(0);assert(!hg1_optics_start_locked());assert(!hg1_optics_set("automatic",NULL));
 assert(runtime_fault(-EIO));recovery_due();gpon_optical_work.pending=false;
 gpon_optical_work_fn(NULL);
 assert(hg1_opt.running && hg1_recovery.successes==1 && gpon_optical_work.pending);
 puts("Actual optical worker: PASS; pending rearm, stop cancellation, and cold recovery.");
}
#endif

static void test_cold_restart(void)
{
 reset(0);
 high_final_readbacks=1;
 assert(!hg1_optics_set("start", NULL));
 assert(bosa_resets==2 && final_power_requests==2 && activation_calls==1);
 assert(firmware_requests==1 && firmware_releases==1);
 assert(hg1_opt.running && !hg1_opt.error && !bosa_cal_error && !luna_optical_init_error);
 assert(!hg1_opt.retry_error);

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
  assert(!hg1_opt.retry_error);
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
 assert(hg1_opt.retry_error==-ETIMEDOUT);
 assert(power_level && disable_level && luna_upstream_closed());

 reset(0);
 tx_fault=TX_ADC_TIMEOUT_ONCE;
 assert(!hg1_optics_set("start", NULL));
 assert(bosa_resets==2 && initial_power_requests==2 && final_power_requests==1);
 assert(hg1_opt.running && !hg1_opt.error && activation_calls==1 && !hg1_opt.retry_error);
 assert(hg1_opt.deadline==15000000000ULL && !hg1_opt.tx_prepare_deadline);
 assert(firmware_requests==1 && firmware_releases==1);

 reset(0);
 tx_fault=TX_ADC_TIMEOUT_SHUTDOWN;
 assert(hg1_optics_set("start", NULL)==-ETIMEDOUT);
 assert(hg1_opt.timeout_source==HG1_TIMEOUT_TX_PREPARE && offload_error==-EBUSY);
 assert(bosa_resets==1 && !final_power_requests && !activation_calls);
 assert(power_level && disable_level && luna_upstream_closed());
 assert(!hg1_opt.retry_error);
#ifdef HG1_OPTICAL_RECOVERY
 /* Real recovery wrapper: E1 remains public while a distinct failed retry
  * E2 is cached and rendered. A later successful attempt clears E2. */
 reset(0);assert(!hg1_optics_start_locked());
 (void)runtime_fault(-EIO);assert(!hg1_opt.running && hg1_opt.error==-EIO);
 unsigned resets=bosa_resets;
 recovery_fault_after_final=final_power_requests;
 high_final_readbacks=1;recovery_fault=RECOVERY_BUDGET_TIGHT;
 assert(hg1_optics_set("recover",NULL)==-EIO);
 assert(bosa_resets==resets+2 && hg1_opt.error==-EIO && hg1_opt.retry_error==-ETIMEDOUT);
 assert(hg1_recovery.last_result==-EIO && !hg1_opt.running && power_level && disable_level);
#ifndef HG1_RUNTIME_MIPS
 struct seq_file diagnostic={0};char expected[64];unsigned before=bus.calls;
 hg1_optics_show(&diagnostic,NULL);
 snprintf(expected,sizeof(expected),"\"retry_error\":%d",-ETIMEDOUT);
 assert(strstr(diagnostic.text,expected) && bus.calls==before);
#endif
 recovery_fault=RECOVERY_OK;high_final_readbacks=0;
 assert(!hg1_optics_set("recover",NULL) && hg1_opt.running && !hg1_opt.error && !hg1_opt.retry_error);
#endif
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

static void admin_stop_emergency(void)
{
 for (unsigned when = 0; when < 3; when++) {
  reset(0);
  assert(!hg1_optics_start_locked() && hg1_opt.running);
  gpon_fsm_state = GPON_O5_OPERATION;
  luna_health_los = 0;
  tx_gate = 1;
  unsigned released = disable_edges;
  admin_emergency = when;
  admin_retire_calls = 0;
  if (!when)
   luna_dis_inhibit = luna_dis_pin_pending = true;
  int expected = when == 2 ? -ETIMEDOUT : 0;
  assert(hg1_optics_set("stop", NULL) == expected);
  assert(admin_retire_calls == !!when && luna_dis_inhibit && luna_dis_pin_pending);
  assert(disable_level && power_level && !tx_process && !tx_gate && disable_edges == released);
  assert(hg1_optics_set("start", NULL) == expected);
  assert(luna_dis_inhibit && luna_dis_pin_pending && disable_level && disable_edges == released);
  assert(!tx_process && !tx_gate);
  /* A clean stop admits receive-only operation. A timeout keeps both pins inhibited. */
  assert(when == 2 ? power_level && !hg1_opt.running : !power_level && hg1_opt.running);
  admin_emergency = 0;
 }
}

static void dis_cold_recovery(void)
{
 admin_stop_emergency();
 reset(0);
 luna_dis_inhibit=luna_dis_pin_pending=true;
 assert(!hg1_optics_start_locked() && hg1_opt.running);
 assert(hg1_opt.sequence.cold_configured && hg1_opt.sequence.post_cold_configured);
 assert(!power_level && disable_level && !disable_edges && !final_power_requests);
 assert(luna_activation_ready && !gpon_hold && !tx_process && !tx_gate);
 assert(dis_rx_starts==1 && !activation_calls && !offload_error);
 assert(hg1_optics_service_locked() && !disable_edges && !final_power_requests);
 assert(!hg1_optics_start_locked() && dis_rx_starts==1);
 luna_dis_inhibit=false;
 luna_nic_reset_pending=true;
 assert(hg1_optics_service_locked() && hg1_opt.running);
 assert(!disable_edges && !final_power_requests && disable_level && !power_level);
 assert(!tx_gate && !tx_process && luna_dis_pin_pending);
 luna_nic_reset_pending=false;
 assert(hg1_optics_service_locked() && hg1_opt.running);
 assert(!luna_dis_pin_pending && !power_level && !disable_level && activation_calls==1);
 assert(event_reads==1 && event_disable_level==0 && final_power_requests==1 && tx_process);

 reset(0);
 clear_during_rx=luna_dis_inhibit=luna_dis_pin_pending=true;
 assert(!hg1_optics_start_locked() && !luna_dis_inhibit && luna_dis_pin_pending);
 assert(!final_power_requests && !disable_edges && !tx_process && disable_level && !power_level);
 clear_during_rx=false;
 assert(hg1_optics_service_locked() && final_power_requests==1 && tx_process);

 reset(0);
 luna_nic_reset_pending=true;
 assert(hg1_optics_start_locked()==-EBUSY);
 assert(!firmware_requests && !initial_power_requests && !disable_edges && !tx_process);
 luna_nic_reset_pending=false;
 assert(!hg1_optics_start_locked() && activation_calls==1 && !disable_level);

 reset(0);
 deny_on_release=true;
 assert(!hg1_optics_start_locked() && hg1_opt.running && luna_activation_ready);
 assert(luna_dis_inhibit && luna_dis_pin_pending && disable_level && !power_level);
 assert(!activation_calls && !tx_process && !tx_gate);
}
#ifdef HG1_TEST_DDMI_GUARD
static void ddmi_finish_limits(void)
{
	struct hg1_ddmi_guard guard = { .late = hg1_optics_ddmi_late, .unit = HG1_DDMI_ADC };

	reset(0);
	hg1_opt.ddmi_polling = true;
	hg1_opt.sequence.ddmi_guard = &guard;
	bus.elapsed = 8000001;
	hg1_opt.deadline = 8000000000ULL;
	hg1_opt.ddmi_last_check_ns = ktime_get_ns();
	for (unsigned n = 0; n < HG1_DDMI_FINISH_CHECKS; n++)
		assert(!hg1_optics_budget());
	assert(hg1_optics_budget() == -ETIMEDOUT);
	assert(hg1_opt.timeout_source == HG1_TIMEOUT_OPERATION);
	hg1_opt.ddmi_finish_checks = 0;
	luna_dis_inhibit = true;
	assert(hg1_optics_budget() == -ETIMEDOUT);
	luna_dis_inhibit = false;
	luna_loss_fault = true;
	assert(hg1_optics_budget() == -ETIMEDOUT);
	luna_loss_fault = false;
	hg1_opt.initial_power_deadline = ktime_get_ns() + NSEC_PER_MSEC;
	assert(hg1_optics_budget() == -ETIMEDOUT);
	hg1_opt.initial_power_deadline = 0;
	hg1_opt.ddmi_polling = false;
	assert(hg1_optics_budget() == -ETIMEDOUT);
	hg1_opt.sequence.ddmi_guard = NULL;
}

static void post_soak_wall_time(void)
{
	const struct {
		const char *name;
		unsigned sleep_us, read_us;
		enum ddmi_injection fault;
		bool vendor_patch, defer;
		int error;
		enum hg1_optics_timeout_source source;
	} cases[] = {
		{ "control" },
		{ "late TX settle", 8100000, 0, DDMI_NO_FAULT, false, true },
		{ "slow successful reads", 0, 500000, DDMI_NO_FAULT, false, true },
		{ "finish deadline", 8500000, 0, DDMI_NO_FAULT, false, false,
		  -ETIMEDOUT, HG1_TIMEOUT_OPERATION },
		{ "restoration readback", 8100000, 0, DDMI_REF_STUCK, false, false, -EIO },
		{ "bus timeout", 8100000, 0, DDMI_BUS_TIMEOUT, false, false,
		  -ETIMEDOUT, HG1_TIMEOUT_I2C_READ },
		{ "shutdown during settle", 8100000, 0, DDMI_SHUTDOWN, false, false, -ESHUTDOWN },
		{ "partial publication", 0, 0, DDMI_PUBLISH_GAP, false, false,
		  -ETIMEDOUT, HG1_TIMEOUT_OPERATION },
		{ "vendor control sequence", 8100000, 0, DDMI_NO_FAULT, true, false,
		  -ETIMEDOUT, HG1_TIMEOUT_OPERATION },
		{ "late supply settle", 0, 0, DDMI_SUPPLY_GAP, false, true },
		{ "accumulated short delays", 0, 40000, DDMI_NO_FAULT, false, true },
	};

	for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
		unsigned long sampled[HG1_OPTICS_CHANNELS];
		reset(0);
		ddmi_injection = DDMI_NO_FAULT;
		inject_wakeup = inject_read = injected_wakes = injected_reads = 0;
		hg1_ddmi_fast_reads = true;
		hg1_ddmi_i2c_khz = 1008;
		assert(!hg1_optics_start_locked());
		bus.registers[0x383] = bus.registers[0x25e] = 0; /* No optical signal. */
		for (unsigned cycle = 1; cycle <= 19; cycle++) {
			assert(hg1_optics_service_locked() && hg1_opt.ddm_cycles == cycle);
			bus.elapsed += 4000000;
			jiffies = (unsigned long)(bus.elapsed / 1000);
		}
		assert(hg1_opt.ddmi_fast_reads == 300 && hg1_opt.sequence.ddmi_phase == 1);
		memcpy(sampled, hg1_opt.sampled, sizeof(sampled));
		hg1_opt.next_event = hg1_opt.next_bandwidth = hg1_opt.next_fsu = jiffies + 20000;
		hg1_opt.parameters[1500] = cases[i].vendor_patch;
		inject_wakeup = cases[i].sleep_us;
		inject_read = cases[i].read_us;
		ddmi_injection = cases[i].fault;

		bool healthy = hg1_optics_service_locked();
#ifndef HG1_RUNTIME_MIPS
		printf("DDMI [%s] cycles=%u fast=%llu poll_ns=%llu max_gap_ns=%llu deferred=%u errno=%d\n",
		       cases[i].name, hg1_opt.ddm_cycles, (unsigned long long)hg1_opt.ddmi_fast_reads,
		       (unsigned long long)hg1_opt.ddmi_poll_ns, (unsigned long long)hg1_opt.ddmi_max_gap_ns,
		       hg1_opt.ddmi_deferred, hg1_opt.error);
#endif
		assert(!hg1_ddmi_fast_failed && !hg1_opt.sequence.ddmi_guard && !hg1_opt.ddmi_polling);
		assert(hg1_opt.error == cases[i].error && hg1_opt.timeout_source == cases[i].source);
		if (cases[i].error) {
			assert(!healthy && !hg1_opt.running && !hg1_opt.ddmi_deferred && power_level && disable_level);
			continue;
		}
		assert(healthy && hg1_opt.running && !hg1_opt.sequence.error && !hg1_opt.map.error);
		assert(!hg1_recovery.pending && !hg1_recovery.attempts);
		if (!cases[i].defer) {
			assert(hg1_opt.ddm_cycles == 20 && !hg1_opt.ddmi_deferred);
			continue;
		}
		assert(hg1_opt.ddm_cycles == 19 && hg1_opt.ddmi_deferred == 1 && !hg1_opt.ddmi.active);
		assert(hg1_opt.ddmi_last_deferred_ns == hg1_opt.ddmi_poll_ns && hg1_opt.sequence.ddmi_phase == 1);
		assert(!memcmp(sampled, hg1_opt.sampled, sizeof(sampled)));
		if (injected_wakes)
			assert(!(bus.registers[0x212] & 8) && (bus.registers[0x24a] & 2));
		if (cases[i].read_us == 500000)
			assert(injected_reads == 1);
		if (cases[i].read_us == 40000)
			assert(injected_reads > 1 && hg1_opt.ddmi_max_gap_ns < HG1_DDMI_LATE_GAP_NS);
		inject_wakeup = inject_read = 0;
		ddmi_injection = DDMI_NO_FAULT;
		assert(hg1_optics_service_locked() && hg1_opt.ddm_cycles == 19);
		bus.elapsed += 4000000;
		jiffies = (unsigned long)(bus.elapsed / 1000);
		assert(hg1_optics_service_locked() && hg1_opt.ddm_cycles == 20 && !hg1_opt.sequence.ddmi_phase);
	}
}
#endif
int main(void) {
#ifdef HG1_TEST_DDMI_RATES
 assert(hg1_ddmi_clock_khz() == 1008);
#endif
#ifdef HG1_OPTICS_TRACE_ONLY
 reset(0);assert(!hg1_optics_start_locked());return 0;
#else
#ifdef HG1_TEST_DDMI_GUARD
 ddmi_finish_limits();
 post_soak_wall_time();
 ddmi_injection=DDMI_NO_FAULT; inject_wakeup=inject_read=injected_wakes=injected_reads=0;
#endif
 unsigned cold_calls,service_calls,faults=0;
 dis_cold_recovery();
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
 test_runtime_again();
 test_rx_with_fibre();
#ifdef HG1_TEST_DDMI_TIMING
 test_ddmi_i2c_timing();
#endif
#ifdef HG1_OPTICAL_RECOVERY
 test_runtime_recovery();
 test_recovery_worker();
#endif
#ifdef HG1_RUNTIME_MIPS
 puts("Optical runtime on big-endian MIPS: PASS; simulated hardware boundaries; target libc/CP0 not emulated.");
#else
 printf("Optical runtime: PASS; %u injected I/O failures; lifecycle, cache age, FSU timeout, capture, and refusal tests. Simulated boundaries only.\n",faults);
#endif
 return 0;
#endif
}
