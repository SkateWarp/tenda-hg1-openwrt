// SPDX-License-Identifier: GPL-2.0-only
/* Included by the Luna driver after its register accessors. The GPON MAC has
 * a burst inhibit independent of the optical receiver and its bias supply. */
#define LUNA_FS_LOFF BIT(14)
#define LUNA_FS_LON  BIT(15)
#define LUNA_ALARM_LOS BIT(0)
#define LUNA_ALARM_LOF BIT(1)

static DEFINE_SPINLOCK(luna_us_lock);
static bool luna_loss_held, luna_loss_owned, luna_loss_fault;
static u32 luna_loss_pending, luna_loss_at;
static bool luna_ds_discard;
/* Only the explicit stop may retain an already active PBUF for queue retirement. */
static bool luna_admin_drain_watch;

/* The first failing observation stays available until driver removal. All
 * fault writes and snapshots share luna_us_lock. No diagnostic reads hardware. */
struct luna_gate_failure {
	const char *reason, *phase;
	int before, expected, observed;
};

static const char *luna_gate_phase = "constructor";
static struct luna_gate_failure luna_gate_first;

static void luna_gate_fault_locked(const char *reason, int before,
				   int expected, int observed)
{
	if (!luna_loss_fault) {
		luna_gate_first.reason = reason;
		luna_gate_first.phase = READ_ONCE(luna_gate_phase);
		luna_gate_first.before = before;
		luna_gate_first.expected = expected;
		luna_gate_first.observed = observed;
	}
	WRITE_ONCE(luna_loss_fault, true);
}

static void gpon_wr_us_unlocked(u32 off, u32 value)
{
	gpon_wr(GPON_GTC_US_WRITE_PROTECT, GPON_US_WP_UNLOCK);
	gpon_wr(off, value);
	gpon_wr(GPON_GTC_US_WRITE_PROTECT, GPON_US_WP_LOCK);
}

static void gpon_wr_us_protected(u32 off, u32 value)
{
	unsigned long flags;

	spin_lock_irqsave(&luna_us_lock, flags);
	if (luna_hg1 && off == GPON_GTC_US_CFG) {
		value &= ~LUNA_FS_LON;
		if (gpon_rd(off) & LUNA_FS_LOFF)
			WRITE_ONCE(luna_loss_held, true);
		else if (luna_loss_held && READ_ONCE(luna_driver_ready))
			/* This write reasserts a hold after another owner cleared
			 * its bit. The constructor keeps foreign ownership across
			 * its MAC reset, during which the hardware loses the bit. */
			WRITE_ONCE(luna_loss_owned, true);
		if (luna_loss_held)
			value |= LUNA_FS_LOFF;
	}
	gpon_wr_us_unlocked(off, value);
	spin_unlock_irqrestore(&luna_us_lock, flags);
}

static void gpon_set_us_start(bool enable)
{
	unsigned long flags;
	u32 val;

	spin_lock_irqsave(&luna_us_lock, flags);
	if (luna_loss_fault || luna_dis_inhibit || luna_dis_pin_pending)
		enable = false;
	val = gpon_rd(GPON_GTC_US_PROC_MODE);
	gpon_wr_us_unlocked(GPON_GTC_US_PROC_MODE, enable ? val | BIT(0) : val & ~BIT(0));
	spin_unlock_irqrestore(&luna_us_lock, flags);
}

/* All RMWs of this word share the lock with the hard IRQ fallback. */
static void luna_pbuf_field(unsigned int bit, u32 value)
{
	unsigned long flags;

	spin_lock_irqsave(&luna_us_lock, flags);
	if (!bit && (luna_loss_fault || luna_dis_inhibit || luna_dis_pin_pending))
		value = 0;
	pi_field(PI_PONIP_CTL_US, bit, bit, value);
	spin_unlock_irqrestore(&luna_us_lock, flags);
}

static u32 luna_loss_levels(void)
{
	u32 status = gpon_rd(GPON_GTC_DS_INTR_STS);
	u32 loss = status & LUNA_ALARM_LOF;

	/* The optical LOS pad can be stolen by a GPIO function. Confirm its
	 * alarm with SerDes darkness. Framer-declared LOF needs no LOS vote. */
	if ((status & LUNA_ALARM_LOS) && SDS_FIB_STATUS &&
			!(sw_rd(SDS_FIB_STATUS) & SDS_FIB_SDS_SDET))
		loss |= LUNA_ALARM_LOS;
	return loss;
}

/* Protected by luna_us_lock. The saved ownership lasts across TO2 and O1. */
static void luna_loss_inhibit_locked(void)
{
	u32 cfg = gpon_rd(GPON_GTC_US_CFG);
	u32 dark = (cfg | LUNA_FS_LOFF) & ~LUNA_FS_LON;
	u32 bits = LUNA_FS_LOFF | LUNA_FS_LON;
	u32 observed;

	WRITE_ONCE(luna_loss_held, true);
	if (!(cfg & LUNA_FS_LOFF))
		WRITE_ONCE(luna_loss_owned, true);
	if (cfg != dark)
		gpon_wr_us_unlocked(GPON_GTC_US_CFG, dark);
	observed = gpon_rd(GPON_GTC_US_CFG) & bits;
	if (observed != LUNA_FS_LOFF) {
		/* Close independent upstream processing as well. A failed optical
		 * inhibit readback requires inspection before traffic can resume. */
		gpon_wr_us_unlocked(GPON_GTC_US_PROC_MODE,
				gpon_rd(GPON_GTC_US_PROC_MODE) & ~BIT(0));
		pi_field(PI_PONIP_CTL_US, 0, 0, 0);
		luna_gate_fault_locked("inhibit-readback", cfg & bits, LUNA_FS_LOFF, observed);
	}
}

static void luna_loss_release_locked(void)
{
	u32 bits = LUNA_FS_LOFF | LUNA_FS_LON;
	u32 cfg, observed;

	if (!luna_loss_held || luna_loss_fault || luna_loss_pending ||
			luna_dis_inhibit || luna_dis_pin_pending ||
			!READ_ONCE(luna_activation_ready) || READ_ONCE(gpon_hold) ||
			READ_ONCE(luna_stopping) || READ_ONCE(luna_nic_reset_pending) ||
			luna_loss_levels())
		return;
	cfg = gpon_rd(GPON_GTC_US_CFG);
	if (cfg & LUNA_FS_LON) {
		luna_gate_fault_locked("release-force-on", -1, 0, cfg & LUNA_FS_LON);
		luna_loss_inhibit_locked();
		return;
	}
	if (luna_loss_owned && (cfg & LUNA_FS_LOFF)) {
		gpon_wr_us_unlocked(GPON_GTC_US_CFG, cfg & ~LUNA_FS_LOFF);
		observed = gpon_rd(GPON_GTC_US_CFG) & bits;
		if (observed) {
			luna_gate_fault_locked("release-readback", cfg & bits, 0, observed);
			luna_loss_inhibit_locked();
			return;
		}
	} else if (cfg & LUNA_FS_LOFF) {
		/* A different owner must release its own inhibit. */
		return;
	}
	WRITE_ONCE(luna_loss_owned, false);
	WRITE_ONCE(luna_loss_held, false);
}

static void luna_loss_mark_fifo_locked(void)
{
	/* The FIFO has an empty flag but no epoch. Recovery must not consume
	 * a POPUP already in the queue when the loss was observed. */
	if (READ_ONCE(gpon_fsm_state) == GPON_O5_OPERATION &&
	    !(gpon_rd(GPON_GTC_DS_PLOAM_IND) & GPON_DS_PLM_BUF_EMPTY))
		luna_ds_discard = true;
}

/* A receiver coming back from an administrative stop must first discard
 * any unread enables which predate this restored DIS session. */
static void luna_dis_rx_begin(void)
{
	unsigned long flags;

	spin_lock_irqsave(&luna_us_lock, flags);
	if (!(gpon_rd(GPON_GTC_DS_PLOAM_IND) & GPON_DS_PLM_BUF_EMPTY))
		luna_ds_discard = true;
	spin_unlock_irqrestore(&luna_us_lock, flags);
}

static u32 luna_loss_now_ms(void)
{
	return (u32)div_u64(ktime_get_boottime_ns(), NSEC_PER_MSEC);
}

/* The IRQ delta only wakes the observer. Latch a sampled assertion and the
 * earliest such time, even if the level clears before bottom-half dispatch. */
static void luna_loss_irq(u32 events)
{
	unsigned long flags;
	u32 loss;

	if (!luna_hg1 || !(events & (LUNA_ALARM_LOS | LUNA_ALARM_LOF)))
		return;
	spin_lock_irqsave(&luna_us_lock, flags);
	if (READ_ONCE(luna_activation_ready) || READ_ONCE(luna_admin_drain_watch)) {
		loss = luna_loss_levels() & events;
		if (loss) {
			if (!luna_loss_pending)
				luna_loss_at = luna_loss_now_ms();
			luna_loss_pending |= loss;
			if (READ_ONCE(luna_admin_drain_watch))
				pi_field(PI_PONIP_CTL_US, 0, 0, 0);
			luna_loss_inhibit_locked();
			luna_loss_mark_fifo_locked();
		}
	}
	spin_unlock_irqrestore(&luna_us_lock, flags);
}

/* The FSM lock serializes the IRQ bottom half, timer and OMCI worker. The
 * IRQ never takes it and may inhibit the transmitter during any of them. */
static void luna_loss_poll(void)
{
	unsigned long flags;
	u32 pending, at, live, now;

	if (!luna_hg1 || !READ_ONCE(luna_activation_ready))
		return;
	spin_lock_irqsave(&luna_us_lock, flags);
	now = luna_loss_now_ms();
	live = luna_loss_levels();
	pending = luna_loss_pending;
	at = luna_loss_at;
	luna_loss_pending = 0;
	if (live) {
		luna_loss_mark_fifo_locked();
		luna_loss_inhibit_locked();
	}
	/* A foreign bit can be released after the state transition callback.
	 * Resume only a state already authorized for acquisition or service.
	 * Preserve inhibition throughout O1, O2, O6 and O7. */
	if (!live && !pending && luna_loss_held && !luna_loss_owned &&
	    !luna_loss_fault && !(gpon_rd(GPON_GTC_US_CFG) & LUNA_FS_LOFF)) {
		u8 state = READ_ONCE(gpon_fsm_state);

		if ((state == GPON_O3_SERIAL || state == GPON_O4_RANGING ||
		     state == GPON_O5_OPERATION) &&
		    (gpon_rd(GPON_GTC_DS_ONU_ID_STATUS) & 0xf) == state)
			luna_loss_release_locked();
		else
			luna_loss_inhibit_locked();
	}
	spin_unlock_irqrestore(&luna_us_lock, flags);
	if (pending)
		gpon_ploam_poll_los(&luna_ploam, pending & LUNA_ALARM_LOS,
				pending & LUNA_ALARM_LOF, at);
	gpon_ploam_poll_los(&luna_ploam, live & LUNA_ALARM_LOS,
			live & LUNA_ALARM_LOF, now);
}

static void luna_loss_state_before(u8 state)
{
	unsigned long flags;

	if (!luna_hg1 || !READ_ONCE(luna_activation_ready) ||
			(state != GPON_O1_INITIAL && state != GPON_O2_STANDBY &&
			 state != GPON_O6_POPUP && state != GPON_O7_EMERGENCY))
		return;
	spin_lock_irqsave(&luna_us_lock, flags);
	luna_loss_inhibit_locked();
	spin_unlock_irqrestore(&luna_us_lock, flags);
}

static void luna_loss_state_after(u8 state)
{
	unsigned long flags;
	u32 observed;

	if (!luna_hg1 || !READ_ONCE(luna_loss_held) ||
			(state != GPON_O3_SERIAL && state != GPON_O4_RANGING &&
			 state != GPON_O5_OPERATION))
		return;
	spin_lock_irqsave(&luna_us_lock, flags);
	/* Confirm silicon reached the requested state before removing the gate. */
	observed = gpon_rd(GPON_GTC_DS_ONU_ID_STATUS) & 0xf;
	if (observed == state)
		luna_loss_release_locked();
	else
		luna_gate_fault_locked("onu-state-readback", -1, state, observed);
	spin_unlock_irqrestore(&luna_us_lock, flags);
}

/* A read of EMPTY ends the ambiguous queue epoch. Sample it under the same
 * lock as the IRQ, so a new assertion cannot be erased by an older reader. */
static bool luna_loss_drop_queued(void)
{
	unsigned long flags;
	bool drop;

	if (!luna_hg1)
		return false;
	spin_lock_irqsave(&luna_us_lock, flags);
	if (gpon_rd(GPON_GTC_DS_PLOAM_IND) & GPON_DS_PLM_BUF_EMPTY)
		luna_ds_discard = false;
	drop = luna_ds_discard || luna_loss_pending || luna_loss_levels();
	spin_unlock_irqrestore(&luna_us_lock, flags);
	return drop;
}

static void luna_loss_forget_pending(void)
{
	unsigned long flags;

	spin_lock_irqsave(&luna_us_lock, flags);
	luna_loss_pending = 0;
	luna_ds_discard = false;
	spin_unlock_irqrestore(&luna_us_lock, flags);
}
