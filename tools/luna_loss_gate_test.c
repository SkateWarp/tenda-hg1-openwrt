// SPDX-License-Identifier: GPL-2.0-only
/* The selected driver supplies its IRQ handler, FSM state callback and protected
 * writes. The register device below models writes, read-clear deltas and injected
 * readback faults. Checks at dispatch observe what the top half actually did. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint64_t u64;
typedef uint32_t u32;
typedef uint8_t u8;
typedef int irqreturn_t;
#define BIT(n) (1U << (n))
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v,x) ((v) = (x))
#define DEFINE_SPINLOCK(v) unsigned v
#define spin_lock_irqsave(lock, flags) do { assert(!*(lock)); ++*(lock); (flags) = 0; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { assert(*(lock) == 1 && !(flags)); --*(lock); } while (0)
#define GPON_GTC_DS_INTR_DLT 0x1000
#define GPON_GTC_DS_INTR_STS 0x1008
#define GPON_GTC_DS_ONU_ID_STATUS 0x1010
#define GPON_GTC_DS_PLOAM_IND 0x1080
#define GPON_GTC_US_CFG 0x5014
#define GPON_GTC_US_PLOAM_CFG 0x5100
#define GPON_GTC_US_WRITE_PROTECT 0x5018
#define GPON_GTC_US_PROC_MODE 0x5200
#define SW_INTR_IMS 0x1d010
#define SW_INTR_GPON BIT(10)
#define GPON_US_WP_UNLOCK 0xcc19U
#define GPON_US_WP_LOCK 0
#define GPON_DS_PLM_BUF_EMPTY BIT(5)
#define GPON_DS_PLM_DEQ BIT(0)
#define GPON_FRAME_NS 125000U
#define NSEC_PER_MSEC 1000000ULL
#define div_u64(n,d) ((n) / (d))
#define GPON_PLOAM_ONU_ID_BROADCAST 0xff
#define PLM_DS_DISABLE_SN 0x06
#define PI_PONIP_CTL_US 0x20d8
#define PI_IO_CMD_0_US 0x5434
#define PI_PON_US_FIFO_CTL 0x20f0
#define SDS_FIB_STATUS 0x28c
#define SDS_FIB_SDS_SDET BIT(17)
enum { IRQ_NONE, IRQ_HANDLED };
enum { GPON_O1_INITIAL = 1, GPON_O2_STANDBY, GPON_O3_SERIAL, GPON_O4_RANGING,
       GPON_O5_OPERATION, GPON_O6_POPUP, GPON_O7_EMERGENCY };

static unsigned flush_edges;
static u32 delta, status, signal, cfg, mode, hw_state, now, pi, at_work, before_state;
static bool unlocked, drop_inhibit, drop_release, drop_state;
static unsigned int scheduled, cfg_writes, clock_count, cfg_reads, pin_reads;
static int pin_set_errno;
static bool luna_driver_ready, luna_hg1, luna_activation_ready, gpon_hold, luna_stopping, luna_nic_reset_pending;
static u8 gpon_fsm_state;
static unsigned luna_ds_last_delta, luna_omci_lock;
static struct { unsigned closed, head, count; } luna_omci;
static unsigned long gpon_rerange_start_j, gpon_rerange_last_log_j, gpon_rerange_cnt;
static unsigned long jiffies, gpon_last_outage_ms, gpon_fsm_ticks, gpon_o5_entry_tick;
static unsigned gpon_avc_sent, gpon_los_run, luna_ds_irqs;
static struct { u8 onu_id; } luna_ploam;
static bool unranged_reseat;
static unsigned gpon_sds_synced, cdr_pulses;
static void gpon_cdr_reseat(void) { ++cdr_pulses; }
static struct { bool los, lof; u32 at; } samples[32];
static unsigned nsamples, gpon_us_feed_rearm_cnt, pi_reopens;
static unsigned fifo_count, forwarded, gpon_ds_rx, luna_rx_burst_idx, luna_ds_unsignalled;
static bool luna_ds_waited, luna_gpon_irq_parked;
static u8 queue_prefix[3];
static u64 luna_ds_rx_ns, luna_ds_carry_ns, luna_ds_arrival_ns;
static unsigned luna_gpon_irq = 9;

#ifdef HAS_RESET_GATE
#define GPON_US_CFG_BEN_POLAR BIT(3)
#define GPON_GTC_US_PLOAM_IND 0x50c0
#define __init
#define pr_err(...) do { } while (0)
static u32 pi_rd(u32 reg)
{
	assert(reg == PI_PONIP_CTL_US);
	return pi;
}
#endif

static u32 gpon_rd(u32 reg)
{
	switch (reg) {
	case GPON_GTC_DS_PLOAM_IND: return fifo_count ? 0 : GPON_DS_PLM_BUF_EMPTY;
	case GPON_GTC_DS_INTR_DLT: { u32 old = delta; delta = 0; return old; }
	case GPON_GTC_DS_INTR_STS: return status;
	case GPON_GTC_US_CFG: ++cfg_reads; return cfg;
	case GPON_GTC_US_PROC_MODE: return mode;
	case GPON_GTC_DS_ONU_ID_STATUS: return hw_state;
	default: assert(0); return 0;
	}
}
static void gpon_wr(u32 reg, u32 value)
{
	if (reg == GPON_GTC_DS_PLOAM_IND) {
		assert(value == GPON_DS_PLM_DEQ && fifo_count);
		--fifo_count;
		return;
	}
	if (reg == GPON_GTC_US_WRITE_PROTECT) {
		assert(value == GPON_US_WP_UNLOCK || !value);
		assert(unlocked != (value != 0));
		unlocked = value != 0;
		return;
	}
#ifdef HAS_RESET_GATE
	if (reg == GPON_GTC_US_PLOAM_CFG || reg == GPON_GTC_US_PLOAM_IND) {
		assert(!value);
		return;
	}
#endif
	assert(unlocked);
	if (reg == GPON_GTC_US_PROC_MODE) { mode = value; return; }
	assert(reg == GPON_GTC_US_CFG);
	assert(!(value & BIT(15))); /* Fail on any force-on write, including transient writes. */
	++cfg_writes;
	if ((drop_inhibit && (value & BIT(14))) || (drop_release && !(value & BIT(14))))
		return;
	cfg = value;
}
static void gpon_field(u32 reg, unsigned hi, unsigned lo, u32 val)
{
	if (reg == GPON_GTC_US_PLOAM_CFG) {
		assert(hi == 4 && lo == 4 && val == (flush_edges % 2));
		assert(cfg & BIT(14));
		++flush_edges;
		return;
	}
	assert(reg == GPON_GTC_DS_ONU_ID_STATUS && hi == 3 && lo == 0);
	before_state = cfg;
	if (!drop_state) hw_state = (hw_state & ~15U) | val;
}
static u32 sw_rd(u32 reg) { assert(reg == SDS_FIB_STATUS); return signal; }
static void sw_wr(u32 reg, u32 val) { assert(reg == SW_INTR_IMS && val == SW_INTR_GPON); }
static void pi_field(u32 reg, unsigned hi, unsigned lo, u32 val)
{
	if (reg == PI_PON_US_FIFO_CTL) return;
	assert(reg == PI_PONIP_CTL_US && hi == lo && hi < 32 && val < 2);
	if (!hi && val) ++pi_reopens;
	pi = (pi & ~BIT(hi)) | (val << hi);
}
static void pi_wr(u32 reg, u32 val)
{
	assert(reg == PI_IO_CMD_0_US && (val == 0x90101050u || val == 0x90101070u));
}
static u32 luna_now_ms(void) { ++clock_count; return now; }
static void schedule_work(void) { ++scheduled; at_work = cfg; }
static void gpon_ploam_poll_los(void *p, bool los, bool lof, u32 at)
{
	assert(p == &luna_ploam && nsamples < sizeof(samples) / sizeof(samples[0]));
	samples[nsamples++] = (typeof(samples[0])){los, lof, at};
}
static u64 ktime_get_boottime_ns(void) { return (u64)now * 1000000; }
static u64 atomic64_xchg(u64 *p, u64 v) { u64 old = *p; *p = v; return old; }
static void atomic64_cmpxchg(u64 *p, u64 old, u64 v) { if (*p == old) *p = v; }
#define atomic64_set(p,v) (*(p) = (v))
/* The input message image is identical either side of the observed FIFO boundary. */
static bool read_popup(u8 *m)
{
	assert(fifo_count);
	memset(m, 0, 13);
	memcpy(m, queue_prefix, 3);
	return true;
}
#define gpon_gtc_ds_ploam_read(io, reg, msg) read_popup(msg)
#define GPON_OLT_DS 1
#define GPON_PLOAM_DS_LEN 13
static bool trace;
static unsigned gpon_last_ds_type;
static bool luna_dis_inhibit, luna_dis_pin_pending;
static unsigned dis_queued, tx_pin_state, writes_high, writes_low;
static int fake_pin;
static int *laser_tx_dis = &fake_pin;
static bool pin_may_sleep, lose_pin_write, fail_pin_read;
static bool gpiod_cansleep(int *p) { assert(p); return pin_may_sleep; }
static int gpiod_set_raw_value(int *p, bool high)
{
	assert(p && !pin_may_sleep);
	if (high) ++writes_high; else ++writes_low;
	if (pin_set_errno) return pin_set_errno;
	if (!lose_pin_write) tx_pin_state = high;
	return 0;
}
static int gpiod_get_raw_value(int *p) { assert(p); ++pin_reads; return fail_pin_read ? -EIO : (int)tx_pin_state; }
#define mod_delayed_work(w,q,d) (++dis_queued)
static bool gpon_ploam_ds_repetitive(u8 kind) { return false; }
static void luna_ploam_capture(unsigned direction, const u8 *m, unsigned length) {}
static void gpon_ploam_ds(void *p, const u8 *msg, unsigned size, u32 ms)
{
	assert(p == &luna_ploam && size == 13);
	assert(!memcmp(queue_prefix, msg, 3)); ++forwarded;
}
#define disable_irq_nosync(...) ((void)0)
#define queue_work(...) schedule_work()
static void luna_log(const char *fmt, ...) {}
#define o5loss_note() ((void)0)
#define o5loss_arm() ((void)0)
#define jiffies_to_msecs(x) (x)
#define msecs_to_jiffies(x) (x)
#define time_after(x,y) ((x) > (y))
#define luna_mark(...) ((void)0)
#define gpon_led_pon_set(...) ((void)0)

#include "driver-under-test.inc"

static void reset_regs(void)
{
	memset(&luna_omci, 0, sizeof(luna_omci));
	status = delta = 0; signal = SDS_FIB_SDS_SDET;
	cfg = BIT(3) | BIT(9); mode = 5; pi = 1;
	hw_state = gpon_fsm_state = GPON_O5_OPERATION;
	luna_driver_ready = luna_activation_ready = luna_hg1 = true;
	luna_dis_inhibit = luna_dis_pin_pending = false;
	pin_may_sleep = lose_pin_write = fail_pin_read = false;
	laser_tx_dis = &fake_pin; dis_queued = tx_pin_state = writes_high = writes_low = 0;
	queue_prefix[0] = 0x42; queue_prefix[1] = 0x0c; queue_prefix[2] = 0;
	unlocked = drop_inhibit = drop_release = drop_state = false;
	gpon_hold = luna_stopping = luna_nic_reset_pending = false;
	scheduled = cfg_writes = clock_count = nsamples = pi_reopens = 0;
	gpon_us_feed_rearm_cnt = flush_edges = 0;
	unranged_reseat = true; gpon_sds_synced = cdr_pulses = 0;
	gpon_fsm_ticks = 200; luna_ploam.onu_id = 0xff;
	fifo_count = forwarded = gpon_ds_rx = 0;
	luna_ds_rx_ns = luna_ds_carry_ns = luna_ds_arrival_ns = 0;
	luna_ds_waited = luna_gpon_irq_parked = false;
#ifdef HAS_FIFO_GATE
	luna_ds_discard = false;
#endif
	now = 1234;
#ifdef HAS_LOSS_GATE
	luna_loss_pending = luna_loss_at = 0;
	pin_set_errno = 0;
	cfg_reads = pin_reads = 0;
#ifdef HAS_GATE_DIAGNOSTICS
	memset(&luna_gate_first, 0, sizeof(luna_gate_first));
	luna_gate_phase = "windows-mapped";
#endif
	luna_loss_held = luna_loss_owned = luna_loss_fault = false;
#endif
}
static void interrupt(u32 event)
{
	delta = event;
	assert(luna_gpon_irq_handler(9, NULL) == (event ? IRQ_HANDLED : IRQ_NONE));
	assert(!delta && !unlocked);
}

#ifdef HAS_ADMIN_DRAIN_WATCH
static void administrative_loss_interrupt(void)
{
	for (unsigned alarm = 0; alarm < 4; alarm++)
		for (unsigned watched = 0; watched <= 1; watched++) {
			reset_regs();
			luna_activation_ready = false;
			luna_admin_drain_watch = watched;
			gpon_hold = true;
			status = alarm == 0 ? 0 : alarm == 3 ? BIT(1) : BIT(0);
			signal = alarm == 2 ? 0 : SDS_FIB_SDS_SDET;
			interrupt(status ? status : BIT(0));
			bool blocked = watched && alarm >= 2;
			assert(luna_loss_held == blocked && !!(pi & 1) == !blocked);
			assert(!blocked || (cfg & BIT(14)));
			status = 0;
			signal = SDS_FIB_SDS_SDET;
			luna_loss_poll();
			luna_loss_release_locked();
			assert(luna_loss_held == blocked && !!(pi & 1) == !blocked);
			assert(!writes_low && !pi_reopens);
		}
	luna_admin_drain_watch = false;
}
#endif

static void irq_before_work(void)
{
	reset_regs();
	status = BIT(1); /* framer LOF while the SerDes still sees light */
	interrupt(BIT(1));
	assert(scheduled == 1);
	assert(at_work & BIT(14));
	assert(cfg == (BIT(3) | BIT(9) | BIT(14)));
}

#ifdef HAS_LOSS_GATE
static void irq_and_poll(void)
{
	reset_regs();
	interrupt(0);
	interrupt(BIT(1)); /* falling-edge delta with a clear level */
	status = BIT(0);
	interrupt(BIT(6)); /* unrelated delta and pin-only LOS */
	interrupt(BIT(0));
	assert(!cfg_writes && !luna_loss_pending);
	signal = 0; interrupt(BIT(0));
	assert(at_work & BIT(14));
	now += 14; status = BIT(1); interrupt(BIT(1));
	assert(luna_loss_pending == 3 && cfg_writes == 1);
	status = 0; signal = SDS_FIB_SDS_SDET;
	now += 50; luna_loss_poll();
	assert(nsamples == 2 && samples[0].los && samples[0].lof && samples[0].at == 1234);
	assert(!samples[1].los && !samples[1].lof && samples[1].at == now);
	assert(cfg & BIT(14));
	luna_omci.head = 2; luna_omci.count = 3; luna_omci.closed = 4;
	gpon_fsm_set_state(GPON_O6_POPUP);
	assert(before_state & BIT(14));
	assert(flush_edges == 2);
	assert(luna_omci.closed == 7 && !luna_omci.head && !luna_omci.count);
	gpon_fsm_set_state(GPON_O5_OPERATION);
	assert((before_state & BIT(14)) && cfg == (BIT(3) | BIT(9)));
	assert(!luna_loss_held && !luna_loss_owned);
}
static void foreign_owner(void)
{
	reset_regs(); cfg |= BIT(14);
	gpon_fsm_set_state(GPON_O6_POPUP);
	gpon_wr_us_protected(GPON_GTC_US_CFG, BIT(4) | BIT(15));
	gpon_fsm_set_state(GPON_O5_OPERATION);
	assert(cfg == (BIT(4) | BIT(14)) && !luna_loss_owned);
}
static void states_and_override(void)
{
	const unsigned hold[] = { GPON_O1_INITIAL, GPON_O2_STANDBY, GPON_O6_POPUP, GPON_O7_EMERGENCY };

	for (unsigned i = 0; i < sizeof(hold) / sizeof(hold[0]); ++i) {
		reset_regs(); cfg |= BIT(15); /* Model a conflicting pre-existing register state. */
		gpon_fsm_set_state(hold[i]);
		assert((cfg & (BIT(14) | BIT(15))) == BIT(14));
		assert(before_state & BIT(14));
		gpon_fsm_set_state(GPON_O3_SERIAL);
#ifdef HAS_DIS_GATE
		if (hold[i] == GPON_O7_EMERGENCY) {
			assert(luna_dis_inhibit && (cfg & BIT(14)) && tx_pin_state);
			continue;
		}
#endif
		assert(cfg == (BIT(3) | BIT(9)));
	}
}
static void blocked_release(void)
{
	for (unsigned test = 0; test < 8; test++) {
		reset_regs();
		gpon_fsm_set_state(GPON_O6_POPUP);
		assert(before_state & BIT(14));
		switch (test) {
		case 0: luna_activation_ready = false; break;
		case 1: gpon_hold = true; break;
		case 2: luna_stopping = true; break;
		case 3: luna_nic_reset_pending = true; break;
		case 4: status = BIT(1); interrupt(BIT(1)); status = 0; break;
		case 5: status = BIT(1); break;
		case 6: drop_state = true; break;
		case 7: drop_release = true; break;
		}
		gpon_fsm_set_state(GPON_O4_RANGING);
		assert(cfg & BIT(14));
		if (test >= 6) {
			assert(luna_loss_fault);
			drop_state = drop_release = false;
			gpon_fsm_set_state(GPON_O4_RANGING);
			assert(cfg & BIT(14));
		}
	}
}
static void inhibit_failure(void)
{
	reset_regs(); drop_inhibit = true;
	status = BIT(1); interrupt(BIT(1));
	assert(luna_loss_fault && !(mode & 1) && !pi);
	gpon_set_us_start(true);
	gpon_us_feed_rearm_light();
	assert(!(mode & 1) && !pi_reopens && !(pi & 1));
#ifdef HAS_FIFO_GATE
	luna_pbuf_field(2, 1);
	luna_pbuf_field(1, 1);
	luna_pbuf_field(0, 1);
	assert(pi == (BIT(1) | BIT(2)) && !pi_reopens);
	luna_loss_forget_pending();
	assert(luna_loss_fault && luna_loss_held);
#endif
	status = 0; drop_inhibit = false;
	luna_loss_poll(); gpon_fsm_set_state(GPON_O6_POPUP);
	gpon_fsm_set_state(GPON_O5_OPERATION);
	assert(luna_loss_fault && !(mode & 1) && !(pi & 1) && (cfg & BIT(14)));
}
static void healthy_rearm(void)
{
	reset_regs(); pi = BIT(4); mode = BIT(2);
	gpon_set_us_start(true);
	gpon_us_feed_rearm_light();
	assert(mode == (BIT(2) | 1) && pi == (BIT(4) | 1));
}
static void poll_fallback(void)
{
	reset_regs(); status = BIT(1);
	luna_loss_poll();
	assert(nsamples == 1 && !samples[0].los && samples[0].lof && (cfg & BIT(14)));
}
#endif
#ifdef HAS_FIFO_GATE
static void externally_released(void)
{
	for (u8 state = GPON_O5_OPERATION; state <= GPON_O6_POPUP; ++state) {
		reset_regs(); cfg |= BIT(14);
		gpon_fsm_set_state(GPON_O6_POPUP);
		if (state == GPON_O5_OPERATION) gpon_fsm_set_state(state);
		assert(!luna_loss_owned && luna_loss_held && (cfg & BIT(14)));
		unsigned old_writes = cfg_writes;
		cfg &= ~BIT(14); /* The component that originally set FSOFF releases it. */
		luna_loss_poll();
		if (state == GPON_O5_OPERATION) {
			assert(!luna_loss_held && !luna_loss_owned && !(cfg & BIT(14)));
			assert(cfg_writes == old_writes);
		} else {
			assert(luna_loss_owned && luna_loss_held && (cfg & BIT(14)));
			gpon_fsm_set_state(GPON_O4_RANGING);
			assert(!luna_loss_held && !(cfg & BIT(14)));
		}
	}
	reset_regs(); luna_driver_ready = false; cfg |= BIT(14);
	gpon_wr_us_protected(GPON_GTC_US_CFG, BIT(9));
	assert(luna_loss_held && !luna_loss_owned);
	cfg &= ~BIT(14); /* MAC reset during the constructor. */
	gpon_wr_us_protected(GPON_GTC_US_CFG, BIT(9));
	assert((cfg & BIT(14)) && !luna_loss_owned);
	luna_driver_ready = true; gpon_fsm_set_state(GPON_O5_OPERATION);
	assert((cfg & BIT(14)) && !luna_loss_owned);
}
static void queued_deny(void)
{
	const u8 cases[][3] = {
		{ 0xff, PLM_DS_DISABLE_SN, 0xff }, { 0x42, PLM_DS_DISABLE_SN, 0xff },
		{ 0xff, PLM_DS_DISABLE_SN, 0x00 }, { 0xff, 0x0c, 0xff },
	};
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
		reset_regs(); fifo_count = 1; memcpy(queue_prefix, cases[i], 3);
		status = BIT(1); interrupt(BIT(1)); status = 0;
		gpon_fsm_set_state(GPON_O6_POPUP);
		luna_ds_ploam_drain(true);
		assert(forwarded == (i == 0) && !fifo_count);
	}
}
static void clock_wrap_and_other_board(void)
{
	reset_regs(); now = 0; status = BIT(1); interrupt(BIT(1));
	now = 1; status = 0; luna_loss_poll();
	assert(nsamples == 2 && !samples[0].at && samples[1].at == 1);
	reset_regs(); status = BIT(1); luna_hg1 = false;
	interrupt(BIT(1)); luna_loss_poll();
	assert(!nsamples && !cfg_writes && !luna_loss_held);
}
static void stale_popup(void)
{
	reset_regs(); fifo_count = 17; status = BIT(1);
	interrupt(BIT(1));
	assert(luna_ds_discard && (cfg & BIT(14)));
	status = 0; gpon_fsm_set_state(GPON_O6_POPUP);
	luna_ds_ploam_drain(true);
	assert(!forwarded && fifo_count == 1 && gpon_ds_rx == 16);
	luna_ds_ploam_drain(false);
	assert(!forwarded && !fifo_count && !luna_ds_discard && gpon_ds_rx == 17);
	fifo_count = 1; interrupt(BIT(10)); luna_ds_ploam_drain(true);
	assert(forwarded == 1 && !fifo_count && gpon_ds_rx == 18);
}
#endif
static void periodic_tx_reset(void)
{
	for (unsigned i=0; i<10; ++i) {
		reset_regs(); gpon_fsm_state = GPON_O3_SERIAL;
		switch (i) {
		case 0: break; /* Ordinary O3 acquisition. */
		case 1: gpon_fsm_state=GPON_O7_EMERGENCY; break;
		case 2: luna_dis_inhibit=true; break;
		case 3: luna_dis_pin_pending=true; break;
		case 4: luna_nic_reset_pending=true; break;
		case 5: luna_stopping=true; break;
		case 6: gpon_fsm_state=GPON_O6_POPUP; break;
		case 7: gpon_fsm_ticks=199; break;
		case 8: luna_ploam.onu_id=0x42; break;
		case 9: luna_hg1=false; gpon_fsm_state=GPON_O7_EMERGENCY; break;
		}
		luna_unranged_reseat_poll();
		unsigned int allowed = i==0 || i==9;
		assert(cdr_pulses==allowed && gpon_sds_synced==allowed);
	}
}
static void restore_o7_from_quiet(void)
{
	reset_regs(); luna_activation_ready = false; gpon_hold = true;
	gpon_fsm_set_state(GPON_O7_EMERGENCY);
	assert(hw_state == GPON_O7_EMERGENCY);
#ifdef HAS_DIS_GATE
	assert((before_state & BIT(14)) && luna_dis_inhibit && luna_dis_pin_pending && tx_pin_state);
	assert(writes_high == 1 && !writes_low && dis_queued == 1);
	assert(!(mode & 1) && !(pi & 1));
#endif
}

#ifdef HAS_DIS_GATE
static void downstream(u8 kind)
{
	u8 message[13] = {0xff, kind, 0};
	memcpy(queue_prefix, message, 3);
	gpon_fsm_handle(message);
}
static void receive_then_authorized_clear(void)
{
	restore_o7_from_quiet();
	downstream(PLM_DS_DISABLE_SN);
	assert(!forwarded); /* RX has not been started. */
	luna_activation_ready = true;
	downstream(0x04); downstream(0x0c); /* Ranging-time and POPUP. */
	assert(!forwarded);
	downstream(PLM_DS_DISABLE_SN); assert(forwarded == 1);
	assert(luna_dis_release_pin() == -EPERM && !writes_low);
	assert(!luna_dis_tx_verified());
	gpon_set_us_start(true); luna_pbuf_field(0,1);
	assert(!(mode & 1) && !(pi & 1));
	luna_dis_applied(false); /* Called after a matching OLT enable has been committed. */
	assert(!luna_dis_inhibit && luna_dis_pin_pending && tx_pin_state && (cfg & BIT(14)));
	downstream(0x0c); assert(forwarded == 1);
	gpon_hold = false; gpon_fsm_set_state(GPON_O2_STANDBY);
	assert(hw_state == GPON_O2_STANDBY);
	gpon_set_us_start(true); luna_pbuf_field(0,1);
	assert(!(mode & 1) && !(pi & 1));
	luna_nic_reset_pending=true;
	assert(luna_dis_release_pin() == -EPERM && !writes_low);
	luna_nic_reset_pending=false; luna_stopping=true;
	assert(luna_dis_release_pin() == -EPERM && !writes_low);
	luna_stopping=false;
	lose_pin_write = true;
	assert(luna_dis_release_pin() == -EIO && !luna_dis_tx_verified() && luna_dis_pin_pending);
	lose_pin_write = false;
	assert(!luna_dis_release_pin() && !tx_pin_state);
	fail_pin_read = true; assert(!luna_dis_tx_verified() && luna_dis_pin_pending);
	fail_pin_read = false; assert(luna_dis_tx_verified() && !luna_dis_pin_pending);
	downstream(0x04); assert(forwarded == 2);
	gpon_fsm_set_state(GPON_O4_RANGING);
	assert(!(cfg & BIT(14)) && !tx_pin_state);
	gpon_set_us_start(true); luna_pbuf_field(0,1);
	assert((mode & 1) && (pi & 1));
}
static void stale_enable_after_rx_restart(void)
{
	restore_o7_from_quiet();
	luna_activation_ready = true;
	queue_prefix[0] = 0xff; queue_prefix[1] = PLM_DS_DISABLE_SN; queue_prefix[2] = 0;
	fifo_count = 2;
	luna_dis_rx_begin(); interrupt(BIT(10));
	assert(luna_ds_discard);
	luna_ds_ploam_drain(true);
	assert(!forwarded && !fifo_count && !luna_ds_discard && tx_pin_state);
	fifo_count = 1; interrupt(BIT(10)); luna_ds_ploam_drain(true);
	assert(forwarded == 1 && !fifo_count);
}
static void emergency_pin_faults(void)
{
	for (unsigned i=0; i<4; ++i) {
		reset_regs();
		if (i==0) laser_tx_dis = NULL;
		if (i==1) pin_may_sleep = true;
		if (i==2) lose_pin_write = true;
		if (i==3) fail_pin_read = true;
		luna_dis_applied(true);
		assert(luna_dis_inhibit && luna_dis_pin_pending && luna_loss_fault && (cfg & BIT(14)));
		luna_dis_applied(false);
		assert(luna_dis_release_pin() < 0 && !writes_low);
		gpon_set_us_start(true); luna_pbuf_field(0,1);
		assert(!(mode & 1) && !(pi & 1));
	}
	reset_regs(); luna_hg1 = false;
	luna_dis_applied(true);
	assert(!writes_high && !writes_low && !cfg_writes && !dis_queued);
}
#endif
/* Exercise the earliest constructor call, before the PON owner runs.
 * The two failures have identical external-ownership and O7 health. */
static void check_first(const char *reason, int before, int expected, int observed)
{
#ifdef HAS_GATE_DIAGNOSTICS
	assert(luna_gate_first.reason && !strcmp(reason, luna_gate_first.reason));
	assert(!strcmp(luna_gate_first.phase, "windows-mapped"));
	assert(luna_gate_first.before == before && luna_gate_first.expected == expected);
	assert(luna_gate_first.observed == observed);
#endif
}

static void early_constructor_faults(void)
{
	const u32 off = BIT(14), on = BIT(15);

	for (unsigned scenario = 0; scenario < 2; ++scenario) {
		reset_regs();
		luna_driver_ready = luna_activation_ready = false;
		gpon_hold = true;
		cfg = BIT(3) | off;
		tx_pin_state = 1; /* Already asserted by the NIC GPIO owner. */
		if (scenario == 0) {
			cfg |= on;
			drop_inhibit = true; /* No protected write sticks at this phase. */
		} else {
			fail_pin_read = true;
		}
		luna_dis_applied(true);
		assert(luna_loss_held && !luna_loss_owned && luna_loss_fault);
		assert(cfg_reads == 2 && cfg_writes == (scenario == 0));
		assert(pin_reads == 1 && writes_high == 1 && !writes_low);
		assert(!pi_reopens && !(pi & 1) && !(mode & 1));
		/* After the MAC reset both bits may read as expected. A later
		 * failure on the other path must not overwrite the first one. */
		drop_inhibit = false;
		fail_pin_read = scenario == 0;
		cfg = BIT(3) | off;
		if (scenario == 1) {
			cfg |= on;
			drop_inhibit = true;
		}
#ifdef HAS_GATE_DIAGNOSTICS
		luna_gate_phase = "runtime";
#endif
		luna_driver_ready = true;
		gpon_fsm_set_state(GPON_O7_EMERGENCY);
		drop_inhibit = fail_pin_read = false;
		cfg = BIT(3) | off;
		luna_dis_applied(true);
		assert(hw_state == GPON_O7_EMERGENCY && gpon_fsm_state == GPON_O7_EMERGENCY);
		assert(luna_loss_held && !luna_loss_owned && luna_loss_fault && !luna_activation_ready);
		assert(tx_pin_state == 1 && (cfg & (off | on)) == off);
		gpon_set_us_start(true); luna_pbuf_field(0, 1);
		assert(!(pi & 1) && !(mode & 1) && !pi_reopens && !writes_low);
		if (scenario == 0)
			check_first("inhibit-readback", off | on, off, off | on);
		else
			check_first("inhibit-gpio-readback", -1, 1, -EIO);
	}

	reset_regs(); cfg = 0; drop_inhibit = true;
	luna_dis_applied(true);
	assert(luna_loss_owned && luna_loss_fault); /* Always-zero has a distinct owner bit. */
	check_first("inhibit-readback", 0, off, 0);

	reset_regs(); cfg = off; pin_set_errno = -EIO;
	luna_dis_applied(true);
	assert(luna_loss_fault && !pin_reads);
	check_first("inhibit-gpio-set", -1, 1, -EIO);

	reset_regs(); cfg = off; lose_pin_write = true;
	luna_dis_applied(true);
	assert(luna_loss_fault && pin_reads == 1);
	check_first("inhibit-gpio-readback", -1, 1, 0);

	reset_regs(); laser_tx_dis = NULL;
	luna_dis_applied(true);
	assert(luna_loss_fault && !pin_reads);
	check_first("inhibit-gpio-absent", -1, 1, -ENODEV);

	reset_regs(); pin_may_sleep = true;
	luna_dis_applied(true);
	assert(luna_loss_fault && !pin_reads);
	check_first("inhibit-gpio-can-sleep", -1, 1, -ENODEV);

	reset_regs(); gpon_fsm_set_state(GPON_O6_POPUP); cfg |= on;
	gpon_fsm_set_state(GPON_O3_SERIAL);
	assert(luna_loss_fault);
	check_first("release-force-on", -1, 0, on);

	reset_regs(); gpon_fsm_set_state(GPON_O6_POPUP); drop_release = true;
	gpon_fsm_set_state(GPON_O3_SERIAL);
	assert(luna_loss_fault);
	check_first("release-readback", off, 0, off);

	reset_regs(); gpon_fsm_set_state(GPON_O6_POPUP); drop_state = true;
	gpon_fsm_set_state(GPON_O3_SERIAL);
	assert(luna_loss_fault);
	check_first("onu-state-readback", -1, GPON_O3_SERIAL, GPON_O6_POPUP);

	reset_regs(); cfg = off; tx_pin_state = 1;
	luna_dis_applied(true);
	assert(!luna_loss_fault && luna_loss_held && !luna_loss_owned);
#ifdef HAS_GATE_DIAGNOSTICS
	assert(!luna_gate_first.reason);
#elif defined(REQUIRE_GATE_DIAGNOSTICS)
	assert(0 && "indistinguishable first causes on original r7");
#endif
}

#ifdef HAS_RESET_GATE
static void after_mac_reset(void)
{
	reset_regs();
	luna_driver_ready = luna_activation_ready = false;
	luna_dis_inhibit = luna_dis_pin_pending = true;
	tx_pin_state = 1;
	cfg = BIT(14) | GPON_US_CFG_BEN_POLAR;
	assert(hg1_close_upstream_for_reset("before", false) == 0);
	assert(luna_loss_held && !luna_loss_owned && !pin_reads);

	cfg = mode = pi = 0; /* The reset drops the inherited hardware hold. */
	assert(hg1_close_upstream_for_reset("after", true) == 0);
	assert(cfg == (BIT(14) | GPON_US_CFG_BEN_POLAR));
	assert(luna_loss_held && !luna_loss_owned && !luna_loss_fault);
	assert(pin_reads == 1 && tx_pin_state && !writes_low);

	reset_regs();
	luna_driver_ready = luna_activation_ready = false;
	luna_dis_inhibit = luna_dis_pin_pending = true;
	cfg = mode = pi = 0;
	tx_pin_state = 1;
	assert(hg1_close_upstream_for_reset("after", false) == 0);
	assert(cfg == GPON_US_CFG_BEN_POLAR && !pin_reads && !writes_high);
	drop_inhibit = true;
	assert(hg1_close_upstream_for_reset("after", true) == -EIO);
	assert(luna_loss_fault && tx_pin_state && !writes_low && !mode && !pi);
	assert(strcmp(luna_gate_first.reason, "inhibit-readback") == 0);
}
#endif

int main(void)
{
#ifdef HAS_RESET_GATE
	after_mac_reset();
#endif
	early_constructor_faults();
#ifdef RESET_ONLY
	periodic_tx_reset();
	puts("PASS guarded periodic SerDes reset");
	return 0;
#endif
	restore_o7_from_quiet();
	periodic_tx_reset();
#ifdef HAS_DIS_GATE
	receive_then_authorized_clear();
	emergency_pin_faults();
	stale_enable_after_rx_restart();
#endif

#ifdef HAS_ADMIN_DRAIN_WATCH
	administrative_loss_interrupt();
#endif
	irq_before_work(); /* Signed r5 fails here. No candidate helper is linked in that run. */
#ifdef HAS_LOSS_GATE
	healthy_rearm();
	inhibit_failure();
	irq_and_poll();
	foreign_owner();
	states_and_override();
	blocked_release();
	poll_fallback();
#ifdef HAS_FIFO_GATE
	stale_popup();
	externally_released();
	queued_deny();
	clock_wrap_and_other_board();
#endif
	puts("PASS RTL9602C IRQ, protected burst gate, state ordering, ownership and readback faults");
#endif
	return 0;
}
