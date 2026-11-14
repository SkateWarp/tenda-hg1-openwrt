/* SPDX-License-Identifier: GPL-2.0-only */
/* Private RAM diagnostic: GPIO13 operating-state comparison, arm H (high
 * control, default) versus arm L (low variant). Included unchanged by the
 * HG1 owner at its single hg1_adc_probe() call site: after cold init,
 * post-cold init and the seven event-setup operations, before any
 * readiness flag is released and before luna_activate_locked(). One
 * attempt per boot. Every exit attempts GPIO13 high restoration in both
 * arms, then the owner's ordinary hg1_optics_stop_locked()
 * shutdown runs; the bulk report is emitted only after that shutdown.
 * No path returns success, so normal activation/ranging is
 * never reached from this diagnostic. Not yet built or run on hardware. */

/* Boot-only, read-only arm selector: false = H (target high), true = L
 * (target low). Both arms make exactly one matched
 * gpiod_set_raw_value(laser_tx_dis, target) preparation call. */
static bool hg1_gpio13_low;
module_param_named(hg1_gpio13_low, hg1_gpio13_low, bool, 0400);
MODULE_PARM_DESC(hg1_gpio13_low,
		 "GPIO13 comparison arm: 0 = high control (H), 1 = low variant (L); read-only, single attempt per boot");

/* Phases make the expected GPIO13 level explicit. BEGIN and CLEANUP expect
 * the quiesce level (high); SETTLE/ADC/GPIO0 expect the arm's target. */
enum {
	HG1_PH_BEGIN = 0,
	HG1_PH_SETTLE,
	HG1_PH_ADC,
	HG1_PH_GPIO0,
	HG1_PH_CLEANUP,
};

struct hg1_adc_sample {
	u64 ns;
	u32 select, mode, us, process, gate;
	int rc, power, disable, pdir, ddir;
	unsigned reg;
	u8 phase;
	char op;
	bool inhibits, closed;
};

#define HG1_ADC_SAMPLES 1024	/* prior ADC run used 394 of 1024 */

static struct {
	bool active, full;
	bool report_pending, gpio0_attempted;
	u8 phase;
	u64 started, deadline, adc_deadline;
	u64 ns10, ns100;
	unsigned count;
	int op_rc, clean_rc, final_rc;
	int gpio0_rc, g0_level, g0_dir;
	int g0_late10, g0_late100;
	int g13_restore_rc, g13_restore_level, g13_restore_dir;
	struct hg1_adc_sample samples[HG1_ADC_SAMPLES];
} hg1_adc;

static int hg1_expected_disable(void)
{
	if (hg1_adc.phase == HG1_PH_BEGIN || hg1_adc.phase == HG1_PH_CLEANUP)
		return 1;
	return hg1_gpio13_low ? 0 : 1;
}

/* One logical boundary: snapshot every observed control, evaluate the
 * phase-aware guard and combine it with the incoming result and the
 * owner/local/ADC budgets into one EFFECTIVE result, which is saved to
 * the sample so a failing boundary is never logged or filtered as a
 * success. Overflow aborts before any further bus I/O. Callers decide
 * what a returned error means; mandatory cleanup records but never aborts
 * and never treats its ignored errors as pin-write failures. The control
 * reads are strictly sequential and the timestamp is taken after them:
 * each snapshot is one ordered pass, not one instant. These deadlines
 * are checked software budgets, not electrical limits. */
static int hg1_record(char op, unsigned reg, int rc)
{
	struct hg1_adc_sample *s;
	int expect = hg1_expected_disable();
	int effective = rc;
	u64 now;

	if (hg1_adc.count >= ARRAY_SIZE(hg1_adc.samples)) {
		hg1_adc.full = true;
		return rc ?: -ENOSPC;
	}
	s = &hg1_adc.samples[hg1_adc.count++];
	s->op = op;
	s->reg = reg;
	s->phase = hg1_adc.phase;
	s->power = gpiod_get_raw_value(laser_tx_pwr);
	s->disable = gpiod_get_raw_value(laser_tx_dis);
	s->pdir = gpiod_get_direction(laser_tx_pwr);
	s->ddir = gpiod_get_direction(laser_tx_dis);
	s->select = sw_rd(SOC_IO_GPIO_EN);
	s->mode = sw_rd(SOC_IO_MODE_EN);
	s->us = gpon_rd(GPON_GTC_US_CFG);
	s->process = gpon_rd(GPON_GTC_US_PROC_MODE);
	s->gate = pi_rd(PI_PONIP_CTL_US);
	s->inhibits = gpon_hold && laser_off && skip_bosa &&
		      !luna_hg1_optics_ready && !luna_activation_ready && !bosa_laser_up;
	/* GPIO0's value is observational only: its read must merely be valid
	 * and is never a prerequisite for the ADC refresh. */
	s->closed = (s->power == 0 || s->power == 1) &&
		    s->disable == expect &&
		    s->pdir == 0 && s->ddir == 0 &&
		    (s->select & (BIT(0) | BIT(13))) == (BIT(0) | BIT(13)) &&
		    s->mode == 0x01024040 &&
		    s->us == GPON_US_CFG_BEN_POLAR &&
		    !(s->process & BIT(0)) && !(s->gate & BIT(0)) &&
		    s->inhibits;
	now = ktime_get_ns();
	s->ns = now - hg1_adc.started;
	if (!effective)
		effective = hg1_optics_budget();
	if (!effective && now >= hg1_adc.deadline)
		effective = -ETIMEDOUT;
	if (!effective && hg1_adc.phase == HG1_PH_ADC &&
	    now >= hg1_adc.adc_deadline)
		effective = -ETIMEDOUT;
	if (!effective && !s->closed)
		effective = -EPERM;
	s->rc = effective;
	return effective;
}

/* Bus-boundary hook, contract unchanged: the owner's read/write/delay
 * wrappers call this before and after every I2C operation and delay. */
static int hg1_adc_observe(char op, unsigned reg, int rc)
{
	if (!hg1_adc.active)
		return rc;
	return hg1_record(op, reg, rc);
}

static int hg1_adc_probe(void)
{
	u32 ignored_power = 0;
	u64 sampled = 0, ns10 = 0, ns100 = 0;
	int op_rc = 0, clean_rc = 0, final_rc;
	int gpio0_rc = 0, g0_level = -1, g0_dir = -1;
	int g0_late10 = -1, g0_late100 = -1;
	int g13_restore_rc = 0, g13_restore_level = -1, g13_restore_dir = -1;
	int ret, g;
	unsigned i;
	bool gpio0_attempted = false;

	lockdep_assert_held(&bosa_lock);
	hg1_adc.active = true;
	hg1_adc.full = false;
	hg1_adc.phase = HG1_PH_BEGIN;
	hg1_adc.count = 0;
	hg1_adc.started = ktime_get_ns();
	hg1_adc.deadline = hg1_adc.started + 1000000000ULL;	/* 1000 ms overall */
	hg1_adc.adc_deadline = hg1_adc.started;		/* armed at ADC entry */

	/* Gate check before any pin change: the independent controller
	 * inhibits, directions, select/mode, software inhibits and the
	 * expected GPIO13 high level must all hold. */
	g = hg1_record('b', 0, hg1_optics_budget());
	if (g) {
		op_rc = g;
		goto cleanup;
	}

	/* Matched preparation: BOTH arms make exactly one
	 * gpiod_set_raw_value(laser_tx_dis, target) call (H target 1,
	 * L target 0), so the arms differ only in the requested level,
	 * not in whether the provider's whole-DATA-word read/modify/write
	 * occurred. The return code is checked, then raw value and
	 * direction, in both arms; never retried. A preparation failure is
	 * a failed arm that still leads to mandatory high restoration and
	 * the ordinary owner shutdown; no conclusion is drawn about its
	 * cause or location. */
	{
		int target = hg1_gpio13_low ? 0 : 1;
		int set_rc, lvl, dir;

		set_rc = gpiod_set_raw_value(laser_tx_dis, target);
		lvl = gpiod_get_raw_value(laser_tx_dis);
		dir = gpiod_get_direction(laser_tx_dis);
		if (set_rc || lvl != target || dir != 0)
			op_rc = set_rc ?: -EIO;
	}
	hg1_adc.phase = HG1_PH_SETTLE;
	g = hg1_record('g', 0, op_rc);
	if (g && !op_rc)
		op_rc = g;
	if (op_rc)
		goto cleanup;

	/* Matched settle in both arms: one deadline-checked 10 ms wait. */
	g = hg1_record('s', 0, hg1_optics_budget());
	if (g) {
		op_rc = g;
		goto cleanup;
	}
	usleep_range(10000, 10200);
	g = hg1_record('S', 0, hg1_optics_budget());
	if (g) {
		op_rc = g;
		goto cleanup;
	}

	/* One TX ADC refresh under the closed upstream gates, bounded by a
	 * 500 ms phase deadline as well as the overall and owner budgets. */
	hg1_adc.phase = HG1_PH_ADC;
	hg1_adc.adc_deadline = ktime_get_ns() + 500000000ULL;
	g = hg1_record('a', 0, hg1_optics_budget());
	if (g) {
		op_rc = g;
		goto cleanup;
	}
	ret = hg1_seq_tx_power_refresh(&hg1_opt.sequence, hg1_opt.parameters,
				       sizeof(hg1_opt.parameters), &ignored_power);
	g = hg1_record('A', 0, ret);
	if (g && !op_rc)
		op_rc = g;
	if (op_rc)
		goto cleanup;

	/* GPIO0 attempt: the production predicate duplicated from the
	 * already-public GPL activation code for diagnosis only (level
	 * first, immediate readback and direction check, original error
	 * retained). A late-low sample can never convert an immediate
	 * failure. Production luna_gpio_drive() is unchanged and is not
	 * called here. */
	hg1_adc.phase = HG1_PH_GPIO0;
	g = hg1_record('p', 0, hg1_optics_budget());
	if (g) {
		op_rc = g;
		goto cleanup;
	}
	gpio0_attempted = true;
	ret = gpiod_direction_output_raw(laser_tx_pwr, false);
	g0_level = gpiod_get_raw_value(laser_tx_pwr);
	g0_dir = gpiod_get_direction(laser_tx_pwr);
	if (!ret && (g0_level != 0 || g0_dir != 0))
		ret = -EIO;
	gpio0_rc = ret;
		/* kept independently; a later low read never erases it */
	if (!op_rc)
		op_rc = ret;
	/* The boundary guard is evaluated with incoming 0 so an independent
	 * inhibit/deadline/overflow failure cannot hide behind GPIO0's own
	 * expected -EIO. Any independent failure ends observation
	 * immediately; an expected -EIO with all independent checks good
	 * continues to the micro-waits and slots. */
	g = hg1_record('P', 0, 0);
	if (g) {
		if (!op_rc)
			op_rc = g;
		goto cleanup;
	}
	/* Guard/budget check before and after each 10 us/90 us wait. */
	g = hg1_record('1', 0, 0);
	if (g) {
		if (!op_rc)
			op_rc = g;
		goto cleanup;
	}
	sampled = ktime_get_ns();
	udelay(10);
	g0_late10 = gpiod_get_raw_value(laser_tx_pwr);
	ns10 = ktime_get_ns() - sampled;
	g = hg1_record('2', 0, 0);
	if (g) {
		if (!op_rc)
			op_rc = g;
		goto cleanup;
	}
	g = hg1_record('3', 0, 0);
	if (g) {
		if (!op_rc)
			op_rc = g;
		goto cleanup;
	}
	udelay(90);
	g0_late100 = gpiod_get_raw_value(laser_tx_pwr);
	ns100 = ktime_get_ns() - sampled;
	g = hg1_record('4', 0, 0);
	if (g) {
		if (!op_rc)
			op_rc = g;
		goto cleanup;
	}

	/* Identical guarded 10 x 10 ms observation slots in both arms. */
	for (i = 0; i < 10; i++) {
		g = hg1_record('t', i, hg1_optics_budget());
		if (g) {
			if (!op_rc)
				op_rc = g;
			break;
		}
		usleep_range(10000, 10200);
		g = hg1_record('T', i, hg1_optics_budget());
		if (g) {
			if (!op_rc)
				op_rc = g;
			break;
		}
	}

cleanup:
	/* Mandatory on every exit and immune to expired budgets, exhausted
	 * buffers and earlier errors: BOTH arms attempt GPIO13 high (arm H
	 * included, so a detected drift-low does not persist until the later
	 * owner shutdown; even a failed low set may have changed the pin).
	 * The setter's return code, raw level and direction are checked
	 * independently of the recorder and kept in fixed locals so they
	 * survive a full buffer. An expired deadline during this mandatory
	 * cleanup is never evidence that the high write itself failed. */
	(void)hg1_record('c', 0, 0);	/* pre-restoration: the preceding
					 * phase's expectation matches the
					 * pin's actual level */
	{
		int rst_rc, lvl, dir;

		rst_rc = gpiod_set_raw_value(laser_tx_dis, true);
		lvl = gpiod_get_raw_value(laser_tx_dis);
		dir = gpiod_get_direction(laser_tx_dis);
		g13_restore_rc = rst_rc;
		g13_restore_level = lvl;
		g13_restore_dir = dir;
		if (rst_rc || lvl != 1 || dir != 0)
			clean_rc = rst_rc ?: -EIO;
	}
	hg1_adc.phase = HG1_PH_CLEANUP;	/* post-restoration expects high */
	(void)hg1_record('C', 0, clean_rc);
	/* Deactivate before returning: the owner's ordinary shutdown that
	 * follows must not be intercepted by this recorder. The bulk
	 * diagnostic report is NOT emitted here; it is deferred until
	 * after that shutdown via hg1_adc_report(), so UART output can
	 * never delay the GPIO0 power-off/quiesce sequence. */
	hg1_adc.active = false;

	/* First-error precedence, main and cleanup retained separately; no
	 * path returns success. -ECANCELED forces the existing owner fail
	 * path into hg1_optics_stop_locked(). Skipped measurements keep
	 * their explicit initialized sentinels. */
	final_rc = op_rc ? op_rc : (clean_rc ? clean_rc : -ECANCELED);
	hg1_adc.op_rc = op_rc;
	hg1_adc.clean_rc = clean_rc;
	hg1_adc.final_rc = final_rc;
	hg1_adc.gpio0_rc = gpio0_rc;
	hg1_adc.g0_level = g0_level;
	hg1_adc.g0_dir = g0_dir;
	hg1_adc.g0_late10 = g0_late10;
	hg1_adc.g0_late100 = g0_late100;
	hg1_adc.g13_restore_rc = g13_restore_rc;
	hg1_adc.g13_restore_level = g13_restore_level;
	hg1_adc.g13_restore_dir = g13_restore_dir;
	hg1_adc.ns10 = ns10;
	hg1_adc.ns100 = ns100;
	hg1_adc.gpio0_attempted = gpio0_attempted;
	hg1_adc.report_pending = true;
	return final_rc;
}

/* Consumes the pending report exactly once, strictly after the owner's
 * ordinary hg1_optics_stop_locked() shutdown. No bus or pin reads or
 * writes, no sleeps, no dynamic allocations: only retained metadata
 * and buffered samples are printed. No I2C payload, calibration or
 * computed power values are logged. Quiet consecutive unchanged bus
 * reads and writes; delays, manual boundaries, ADC-status registers
 * and any boundary carrying a result are always printed. If no probe
 * ran, this is a no-op. */
static void hg1_adc_report(void)
{
	unsigned i;

	if (!hg1_adc.report_pending)
		return;
	hg1_adc.report_pending = false;
	for (i = 0; i < hg1_adc.count; i++) {
		const struct hg1_adc_sample *s = &hg1_adc.samples[i];

		if (i && i + 1 < hg1_adc.count &&
		    (s->op == 'r' || s->op == 'R' || s->op == 'w' || s->op == 'W') &&
		    s->reg != 0x212 && !s->rc &&
		    s->power == hg1_adc.samples[i - 1].power &&
		    s->disable == hg1_adc.samples[i - 1].disable)
			continue;
		pr_info("luna-gpon: RAM ADC sample=%u ns=%llu ph=%u op=%c reg=%x power=%d disable=%d pdir=%d ddir=%d select=%08x mode=%08x us=%08x process=%08x gate=%08x inhibits=%u closed=%u rc=%d\n",
			i, (unsigned long long)s->ns, s->phase, s->op, s->reg,
			s->power, s->disable, s->pdir, s->ddir, s->select,
			s->mode, s->us, s->process, s->gate,
			(unsigned)s->inhibits, (unsigned)s->closed, s->rc);
	}
	pr_info("luna-gpon: RAM GPIO0 timing arm=%c attempted=%u requested=0 immediate=%d direction=%d late10=%d late100=%d ns10=%llu ns100=%llu result=%d\n",
		hg1_gpio13_low ? 'L' : 'H', (unsigned)hg1_adc.gpio0_attempted,
		hg1_adc.g0_level, hg1_adc.g0_dir, hg1_adc.g0_late10,
		hg1_adc.g0_late100, (unsigned long long)hg1_adc.ns10,
		(unsigned long long)hg1_adc.ns100, hg1_adc.gpio0_rc);
	pr_info("luna-gpon: RAM GPIO13 compare arm=%c main_rc=%d cleanup_rc=%d final_rc=%d g13_restore_rc=%d g13_restore_level=%d g13_restore_dir=%d boundaries=%u recorder_full=%u slots_expected=10 deadlines_ms=1000/500\n",
		hg1_gpio13_low ? 'L' : 'H', hg1_adc.op_rc, hg1_adc.clean_rc,
		hg1_adc.final_rc, hg1_adc.g13_restore_rc,
		hg1_adc.g13_restore_level, hg1_adc.g13_restore_dir,
		hg1_adc.count, (unsigned)hg1_adc.full);
}
