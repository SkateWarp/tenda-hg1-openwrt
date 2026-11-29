/* SPDX-License-Identifier: GPL-2.0-only */
/* HG1 RTL8290B owner. Included after the Luna activation/GPIO helpers.
 * bosa_lock owns every byte, sample, capture and lifecycle transition.
 * The GPON FSM never takes this lock and remains schedulable during ADC waits.
 * A verified high readback at the final power request or expiry of the
 * transmit preparation interval allows one cold restart after shutdown.
 * All retries use the same validated factory calibration.
 * Stock GPIO levels are reproduced; optical silence requires board validation.
 */
#ifdef CONFIG_LUNA_HG1_OPTICS
#include "hg1/hg1_optics_sequence.h"

static void hg1_optics_recovery_cancel_locked(void);
static void hg1_optics_recovery_stopped_locked(int error);
static void hg1_optics_recovery_started_locked(void);

#define HG1_DDMI_RX_PER_POLL 4
#define HG1_DDMI_WINDOW_MS 20000
/* A half-second gap is already far beyond the longest DDMI settle request
 * (10 ms). Stop admitting new measurements at the next clean boundary.
 * Only an in-flight passive read or unpatched ADC unit may finish after
 * the normal deadline. Both caps are absolute for the entire owner poll. */
#define HG1_DDMI_LATE_GAP_NS (500ULL * NSEC_PER_MSEC)
#define HG1_DDMI_ADMISSION_NS (1000ULL * NSEC_PER_MSEC)
#define HG1_DDMI_FINISH_NS (250ULL * NSEC_PER_MSEC)
#define HG1_DDMI_FINISH_CHECKS 64

static bool hg1_ddmi_fast_reads = true;
module_param(hg1_ddmi_fast_reads, bool, 0644);
MODULE_PARM_DESC(hg1_ddmi_fast_reads, "Select faster I2C for passive DDMI temperature reads");

static unsigned int hg1_ddmi_i2c_khz = 1008;

#ifdef __KERNEL__
static int hg1_ddmi_i2c_set(const char *value, const struct kernel_param *kp)
{
	unsigned int khz;
	int ret = kstrtouint(value, 10, &khz);

	if (ret)
		return ret;
	if (khz != 100 && khz != 400 && khz != 1000 && khz != 1008)
		return -EINVAL;
	WRITE_ONCE(*(unsigned int *)kp->arg, khz);
	return 0;
}

static const struct kernel_param_ops hg1_ddmi_i2c_ops = {
	.set = hg1_ddmi_i2c_set,
	.get = param_get_uint,
};
module_param_cb(hg1_ddmi_i2c_khz, &hg1_ddmi_i2c_ops, &hg1_ddmi_i2c_khz, 0644);
MODULE_PARM_DESC(hg1_ddmi_i2c_khz, "I2C profile for fast passive DDMI reads (100, 400, 1000 or 1008 kHz)");
#endif

/* Retain the fast transfer fault for diagnostics until reboot.
 * The stock-divider trial keeps its selected rate after a fault.
 */
static bool hg1_ddmi_fast_failed;

enum hg1_optics_timeout_source {
	HG1_TIMEOUT_UNCLASSIFIED,
	HG1_TIMEOUT_OPERATION,
	HG1_TIMEOUT_INITIAL_POWER,
	HG1_TIMEOUT_TX_PREPARE,
	HG1_TIMEOUT_I2C_READ,
	HG1_TIMEOUT_I2C_WRITE,
	HG1_TIMEOUT_FSU,
};

static struct {
	struct hg1_optics_map map;
	struct hg1_seq_startup sequence;
	u8 parameters[HG1_OPTICS_PARAMETER_BYTES];
	struct hg1_seq_ddmi_result sample;
	struct hg1_seq_ddmi_work ddmi;
	unsigned long ddmi_expires;
	unsigned long sampled[HG1_OPTICS_CHANNELS];
	unsigned long next_fsu, next_ddm, next_event, next_bandwidth, o5_since;
	u64 deadline;
	u64 ddmi_temperature_ns, ddmi_temperature_reads, ddmi_fast_reads;
	u64 ddmi_poll_ns, ddmi_last_check_ns, ddmi_max_gap_ns, ddmi_last_deferred_ns;
	u32 ddmi_deferred;
	unsigned int ddmi_finish_checks;
	bool attempted, running, ddmi_polling;
	int error, retry_error;
	u64 initial_power_deadline;
	u64 tx_prepare_deadline;
	enum hg1_optics_timeout_source timeout_source;
	unsigned int timeout_register;
	u32 event_cycles, bandwidth_cycles, ddm_cycles;
} hg1_opt;
static struct proc_dir_entry *hg1_optics_proc;
static u32 hg1_optics_worker_runs;

static int hg1_optics_check_tx_inhibit_locked(bool disable)
{
	const u32 pins = BIT(0) | BIT(13);

	lockdep_assert_held(&bosa_lock);
	if (READ_ONCE(luna_activation_ready) ||
	    !luna_upstream_closed() ||
	    (sw_rd(SOC_IO_GPIO_EN) & pins) != pins ||
	    sw_rd(SOC_IO_MODE_EN) != 0x01024040)
		return -EPERM;

	if (gpiod_get_raw_value(laser_tx_dis) != disable ||
	    gpiod_get_direction(laser_tx_dis) != 0)
		return -EIO;
	return 0;
}

static int hg1_optics_read_tx_locked(bool disable)
{
	int ret = hg1_optics_check_tx_inhibit_locked(disable);

	if (ret)
		return ret;
	if (gpiod_get_direction(laser_tx_pwr) != 0)
		return -EIO;
	return gpiod_get_raw_value(laser_tx_pwr);
}

/* The MAC verifies the power state established by this owner on both
 * sides of the TX_DISABLE transition while upstream is still gated.
 */
static int hg1_optics_check_tx_locked(bool disable)
{
	int ret = hg1_optics_read_tx_locked(disable);

	if (ret < 0)
		return ret;
	return ret ? -EIO : 0;
}

static bool hg1_optics_inhibited(void)
{
	return gpon_hold && laser_off && skip_bosa && !luna_hg1_optics_ready &&
	       !bosa_laser_up && luna_ploam_cfg_live.hold;
}

static int hg1_optics_timeout(enum hg1_optics_timeout_source source, unsigned int reg)
{
	hg1_opt.timeout_source = source;
	hg1_opt.timeout_register = reg;
	return -ETIMEDOUT;
}

/* Report only after the shutdown path has reasserted the transmit holds. */
static void hg1_optics_report_timeout(const char *stage, int error)
{
	static const char *const sources[] = {
		[HG1_TIMEOUT_UNCLASSIFIED] = "operation returned ETIMEDOUT",
		[HG1_TIMEOUT_OPERATION] = "operation deadline",
		[HG1_TIMEOUT_INITIAL_POWER] = "initial power deadline",
		[HG1_TIMEOUT_TX_PREPARE] = "transmit preparation deadline",
		[HG1_TIMEOUT_I2C_READ] = "I2C read",
		[HG1_TIMEOUT_I2C_WRITE] = "I2C write",
		[HG1_TIMEOUT_FSU] = "FSU completion deadline",
	};
	const char *source = sources[hg1_opt.timeout_source];

	if (error != -ETIMEDOUT)
		return;
	if (hg1_opt.timeout_register)
		pr_err("luna-gpon: HG1 optical timeout during %s: %s at register %#x\n",
		       stage, source, hg1_opt.timeout_register);
	else
		pr_err("luna-gpon: HG1 optical timeout during %s: %s\n",
		       stage, source);
}

static bool hg1_optics_ddmi_late(void)
{
	u64 now = ktime_get_ns();

	return hg1_opt.ddmi_max_gap_ns >= HG1_DDMI_LATE_GAP_NS ||
	       now >= hg1_opt.deadline || hg1_opt.deadline - now <= HG1_DDMI_ADMISSION_NS;
}

static int hg1_optics_budget(void)
{
	u64 now = ktime_get_ns();
	u64 deadline = hg1_opt.initial_power_deadline ?: hg1_opt.tx_prepare_deadline;
	int ret;

	lockdep_assert_held(&bosa_lock);
	if (luna_stopping)
		return -ESHUTDOWN;
	if (hg1_opt.ddmi_polling) {
		u64 gap = now - hg1_opt.ddmi_last_check_ns;

		if (gap > hg1_opt.ddmi_max_gap_ns)
			hg1_opt.ddmi_max_gap_ns = gap;
		hg1_opt.ddmi_last_check_ns = now;
	}
	if (now >= hg1_opt.deadline) {
		struct hg1_ddmi_guard *guard = hg1_opt.sequence.ddmi_guard;

		if (!hg1_opt.ddmi_polling || !guard || guard->unit == HG1_DDMI_STRICT ||
		    deadline || READ_ONCE(luna_loss_fault) || READ_ONCE(luna_dis_inhibit) ||
		    READ_ONCE(luna_dis_pin_pending) ||
		    READ_ONCE(luna_nic_reset_pending) ||
		    now - hg1_opt.deadline >= HG1_DDMI_FINISH_NS ||
		    hg1_opt.ddmi_finish_checks >= HG1_DDMI_FINISH_CHECKS)
			return hg1_optics_timeout(HG1_TIMEOUT_OPERATION, 0);
		hg1_opt.ddmi_finish_checks++;
	}
	if (!deadline)
		return 0;
	if (now >= deadline)
		return hg1_optics_timeout(hg1_opt.initial_power_deadline ?
					  HG1_TIMEOUT_INITIAL_POWER : HG1_TIMEOUT_TX_PREPARE, 0);
	if (!hg1_optics_inhibited())
		return -EPERM;
	ret = hg1_optics_read_tx_locked(hg1_opt.initial_power_deadline != 0);
	return ret < 0 ? ret : 0;
}

/* The RTL8290B register interface can answer while GPIO0 still reads high
 * after a low request. Verify power after the chip reset, before loading
 * calibration, with TX_DISABLE asserted and upstream gates closed.
 */
static int hg1_optics_request_power_locked(void)
{
	int ret = hg1_optics_budget();

	if (ret)
		return ret;
	if (!hg1_optics_inhibited())
		return -EPERM;
	ret = hg1_optics_check_tx_inhibit_locked(true);
	if (ret)
		return ret;

	hg1_opt.initial_power_deadline = ktime_get_ns() + 750 * NSEC_PER_MSEC;
	ret = gpiod_direction_output_raw(laser_tx_pwr, false);
	return ret ?: hg1_optics_budget();
}

static int hg1_optics_check_power_after_reset_locked(void *ctx)
{
	int ret;

	lockdep_assert_held(&bosa_lock);
	if (!hg1_opt.initial_power_deadline)
		return -EINVAL;
	for (;;) {
		ret = hg1_optics_budget();
		if (ret)
			return ret;
		ret = gpiod_get_raw_value(laser_tx_pwr);
		if (ret < 0)
			return ret;
		if (ktime_get_ns() >= hg1_opt.initial_power_deadline)
			return hg1_optics_timeout(HG1_TIMEOUT_INITIAL_POWER, 0);
		if (!ret) {
			hg1_opt.initial_power_deadline = 0;
			return 0;
		}
		usleep_range(10000, 11000);
	}
}

static unsigned int hg1_ddmi_clock_khz(void)
{
	unsigned int khz = READ_ONCE(hg1_ddmi_i2c_khz);

	if (!READ_ONCE(hg1_ddmi_fast_reads) ||
	    (hg1_ddmi_fast_failed && khz != 1008))
		return 50;
	return khz;
}

static int hg1_optics_read_temperature(unsigned int reg)
{
	unsigned int khz = hg1_ddmi_clock_khz();
	u64 started = ktime_get_ns();
	int ret;

	if (khz != 50) {
		ret = bosa_i2c_read_hg1_temperature(reg, khz);
		hg1_opt.ddmi_fast_reads++;
		if (ret < 0)
			hg1_ddmi_fast_failed = true;
	} else {
		ret = bosa_read_reg(reg);
	}
	hg1_opt.ddmi_temperature_reads++;
	hg1_opt.ddmi_temperature_ns += ktime_get_ns() - started;
	return ret;
}

static int hg1_optics_read(void *ctx, unsigned reg, u8 *value)
{
	int ret = hg1_optics_budget();
	if (ret) return ret;
	if (hg1_opt.ddmi_polling && reg >= 0x302 && reg <= 0x304)
		ret = hg1_optics_read_temperature(reg);
	else
		ret = bosa_read_reg(reg);
	if (ret < 0)
		return ret == -ETIMEDOUT ? hg1_optics_timeout(HG1_TIMEOUT_I2C_READ, reg) : ret;
	*value = ret;
	return hg1_optics_budget();
}
static int hg1_optics_write(void *ctx, unsigned reg, u8 value)
{
	int ret = hg1_optics_budget();
	if (ret) return ret;
	ret = bosa_write_reg(reg, value);
	if (ret)
		return ret == -ETIMEDOUT ? hg1_optics_timeout(HG1_TIMEOUT_I2C_WRITE, reg) : ret;
	return hg1_optics_budget();
}
static int hg1_optics_delay(void *ctx, unsigned low, unsigned high)
{
	int ret = hg1_optics_budget();
	if (ret) return ret;
	if (!low || high < low || high > 1000000) return -EINVAL;
	usleep_range(low, high + (low == high ? 100 : 0));
	return hg1_optics_budget();
}
static u64 hg1_optics_time(void *ctx)
{
	return div_u64(ktime_get_ns(), 1000);
}
/* Exactly the SDK GPON capture window, translated into the existing mapping.
 * All generic capture writers are excluded for HG1, including diagnostic mode.
 */
static int hg1_optics_capture_read(void *ctx, unsigned reg, unsigned *value)
{
	int ret = hg1_optics_budget();
	if (ret) return ret;
	if (reg != 0x702010 && (reg < 0x702400 || reg > 0x7024fc || (reg & 3)))
		return -EINVAL;
	*value = gpon_rd(reg - 0x700000);
	return 0;
}
static int hg1_optics_capture_write(void *ctx, unsigned reg, unsigned value)
{
	int ret = hg1_optics_budget();
	if (ret) return ret;
	if (reg != 0x70200c || (value != 0 && value != 0x4020 && value != 0x8020))
		return -EINVAL;
	gpon_wr(GPON_BWMAP_CTRL, value);
	return 0;
}

static int hg1_optics_restore_tx_disable_locked(int first)
{
	int restore;

	/* A failed setter may already have changed the pin. Restore the
	 * inhibit before observing the deadline or reporting either error.
	 */
	restore = gpiod_set_raw_value(laser_tx_dis, true);
	if (!first && ktime_get_ns() >= hg1_opt.tx_prepare_deadline)
		first = hg1_optics_timeout(HG1_TIMEOUT_TX_PREPARE, 0);
	hg1_opt.tx_prepare_deadline = 0;
	if (!restore) {
		int power = first ? hg1_optics_read_tx_locked(true) :
				    hg1_optics_check_tx_locked(true);

		if (power < 0)
			restore = power;
	}
	if (restore)
		pr_err("luna-gpon: HG1 TX preparation could not verify restored state: %d\n",
		       restore);
	return first ?: (restore ?: hg1_optics_budget());
}

/* The B chip latches its status events here. The GPIO provider cannot
 * deliver their interrupt, so the optical worker polls them at runtime.
 */
static int hg1_optics_setup_events_locked(void)
{
	unsigned int ignored;
	int ret;

	ret = hg1_map_write(&hg1_opt.map, 0x259, 0xff);
	if (!ret) ret = hg1_map_write(&hg1_opt.map, 0x25a, 0xff);
	if (!ret) ret = hg1_map_write(&hg1_opt.map, 0x381, 1);
	if (!ret) ret = hg1_map_read(&hg1_opt.map, 0x384, &ignored);
	if (!ret) ret = hg1_map_read(&hg1_opt.map, 0x385, &ignored);
	if (!ret) ret = hg1_map_write(&hg1_opt.map, 0x259, 0xfe);
	if (!ret) ret = hg1_map_write(&hg1_opt.map, 0x25a, 0xff);
	return ret;
}

/* Lower GPIO13 before reading the event status, as V26 does. Keep
 * event setup and calibrated TX acquisition inside the guarded interval.
 */
static int hg1_optics_prepare_tx_locked(bool *power_stayed_high)
{
	u32 sample;
	int first, power;

	first = hg1_optics_budget();
	if (first)
		return first;
	if (!hg1_optics_inhibited())
		return -EPERM;
	first = hg1_optics_read_tx_locked(true);
	if (first < 0)
		return first;

	/* Bound the interval from the first GPIO13 write to its restoration. */
	hg1_opt.tx_prepare_deadline = ktime_get_ns() + 500000000ULL;
	first = luna_dis_release_pin();
	if (!first)
		first = hg1_optics_delay(NULL, 10000, 10200);
	if (!first)
		first = hg1_optics_setup_events_locked();
	while (!first) {
		bool gate_busy;

		first = hg1_seq_tx_power_try(&hg1_opt.sequence, hg1_opt.parameters,
					    sizeof(hg1_opt.parameters), &sample, &gate_busy);
		if (first != -EAGAIN || !gate_busy)
			break;
		/* Only the initial ADC gate is read-only. ERC may already have
		 * issued a command when it defers, so never retry that path here. */
		first = hg1_optics_delay(NULL, 10000, 10200);
	}
	if (!first)
		first = hg1_optics_budget();
	if (!first)
		first = gpiod_direction_output_raw(laser_tx_pwr, false);
	if (!first) {
		power = hg1_optics_read_tx_locked(false);
		*power_stayed_high = power == 1;
		first = power > 0 ? -EIO : power;
	}
	if (!first)
		first = hg1_optics_budget();

	return hg1_optics_restore_tx_disable_locked(first);
}

static bool hg1_admin_retire_allowed(void)
{
	return luna_hg1_optics_ready && hg1_opt.running && luna_activation_ready &&
	       READ_ONCE(gpon_fsm_state) == GPON_O5_OPERATION &&
	       !READ_ONCE(luna_health_los) && !READ_ONCE(luna_loss_held) &&
	       !READ_ONCE(luna_loss_fault) && !READ_ONCE(luna_dis_inhibit) &&
	       !READ_ONCE(luna_dis_pin_pending) &&
	       !luna_stopping && !READ_ONCE(luna_nic_reset_pending) &&
	       laser_tx_dis && laser_tx_pwr;
}

static int hg1_optics_stop_mode_locked(int error, bool administrative)
{
	bool drain = administrative && !error && hg1_admin_retire_allowed();
	const char *phase = "retired", *wait = NULL;
	int stop_rc, power;
	lockdep_assert_held(&bosa_lock);
	hg1_optics_recovery_cancel_locked();
	hg1_opt.running = false;
	/* A dispatched worker may be waiting for bosa_lock. It will see the stop. */
	cancel_delayed_work(&gpon_optical_work);
	hg1_opt.initial_power_deadline = 0;
	luna_hg1_optics_ready = false;
	gpon_hold = laser_off = skip_bosa = true;
	/* Stop timer/IRQ consumers before changing the FSM configuration. */
	stop_rc = drain ? luna_quiesce_begin_mode_locked(&drain) : luna_quiesce_begin_locked();
	luna_ploam_cfg_live.hold = true;
	power = luna_gpio_drive(laser_tx_pwr, true, "HG1 TX power off");
	/* Cut TX power before waiting on the accelerator, including when the
	 * independent TX_DISABLE operation failed. */
	stop_rc = stop_rc ?: power;
	if (drain && !stop_rc) {
		/* The shifter is closed and both output GPIOs were independently
		 * driven high and read back. Their pad mux must still reach the board. */
		const u32 pins = BIT(0) | BIT(13);

		if ((sw_rd(SOC_IO_GPIO_EN) & pins) != pins ||
		    sw_rd(SOC_IO_MODE_EN) != 0x01024040 || !luna_gtc_upstream_closed())
			stop_rc = -EIO;
	}
	if (drain && stop_rc)
		luna_pbuf_field(0, 0);
	stop_rc = luna_quiesce_finish_locked(stop_rc);
	if (drain) {
		if (!stop_rc && !READ_ONCE(luna_loss_held) && !READ_ONCE(luna_loss_fault) &&
		    !READ_ONCE(luna_dis_inhibit) && !READ_ONCE(luna_dis_pin_pending) &&
		    !READ_ONCE(luna_nic_reset_pending) && !luna_loss_levels() &&
		    (pi_rd(PI_PONIP_CTL_US) & BIT(0)))
			stop_rc = luna_data_retire_stage(&phase, &wait);
		else
			phase = "inhibited";
		/* Full closure is mandatory even if a command remains in flight. */
		luna_pbuf_field(0, 0);
		luna_admin_retire_closed = luna_upstream_closed();
		if (!luna_admin_retire_closed && !stop_rc) {
			phase = "pbuf-close";
			stop_rc = -EIO;
		}
		luna_admin_retire.phase = phase;
		luna_admin_retire.wait = wait;
		luna_admin_retire.error = stop_rc;
	} else if (administrative) {
		luna_admin_retire_closed = -1;
		luna_admin_retire.phase = "hard-stop";
		luna_admin_retire.wait = NULL;
		luna_admin_retire.error = stop_rc;
	}
	if (administrative)
		WRITE_ONCE(luna_admin_drain_watch, false);
	bosa_laser_up = 0;
	memset(&hg1_opt.ddmi, 0, sizeof(hg1_opt.ddmi));
	memset(&hg1_opt.sample, 0, sizeof(hg1_opt.sample));
	memset(&luna_optic_last, 0, sizeof(luna_optic_last));
	if (!hg1_opt.error)
		hg1_opt.error = error ?: stop_rc;
	luna_optical_init_error = bosa_cal_error = hg1_opt.error;
	if (stop_rc)
		pr_err("luna-gpon: HG1 optical stop incomplete (%d)\n", stop_rc);
	hg1_optics_recovery_stopped_locked(stop_rc);
	return stop_rc;
}

static int hg1_optics_stop_locked(int error)
{
	return hg1_optics_stop_mode_locked(error, false);
}

static bool hg1_optics_restart_allowed(void)
{
	return hg1_opt.attempted && !hg1_opt.running && !hg1_opt.error &&
	       !luna_stopping && hg1_optics_inhibited();
}

/* The optical receiver remains powered in DIS. Keep the normal cold/post-cold
 * calibration, but postpone the stage that physically opens TX_DISABLE. */
static int hg1_optics_arm_service_locked(bool *power_stayed_high)
{
	bool tx_prepared = false;
	int ret;

	if (!READ_ONCE(luna_dis_inhibit)) {
		ret = hg1_optics_prepare_tx_locked(power_stayed_high);
		if (ret && !READ_ONCE(luna_dis_inhibit))
			return ret;
		tx_prepared = !ret;
	}
	luna_hg1_optics_ready = true;
	gpon_hold = laser_off = skip_bosa = false;
	luna_ploam_cfg_live.hold = false;
	/* A concurrent durable clear cannot substitute for the skipped
	 * preparation. The worker owns the next attempt under bosa_lock. */
	if (!tx_prepared || READ_ONCE(luna_dis_inhibit)) {
		bosa_laser_up = 0;
		return luna_dis_rx_only_locked();
	}
	bosa_laser_up = 1;
	return luna_activate_locked(false);
}

static int hg1_optics_start_attempt_locked(const struct firmware *fw, u64 deadline,
					   bool *can_retry)
{
	const struct hg1_seq_startup_timeouts timeout = {2000000, 2000000, 2000000};
	const char *stage = "quiesce";
	bool power_stayed_high = false;
	int ret;

	*can_retry = false;
	memset(&hg1_opt, 0, sizeof(hg1_opt));
	memcpy(hg1_opt.parameters, fw->data, sizeof(hg1_opt.parameters));
	hg1_opt.attempted = true;
	hg1_opt.map.bus.read = hg1_optics_read;
	hg1_opt.map.bus.write = hg1_optics_write;
	hg1_opt.map.bus.delay_us = hg1_optics_delay;
	hg1_opt.map.bus.time_us = hg1_optics_time;
	hg1_opt.sequence.map = &hg1_opt.map;
	hg1_opt.sequence.check_power_after_reset = hg1_optics_check_power_after_reset_locked;
	hg1_opt.sequence.mode = 0;
	hg1_opt.deadline = deadline;
	ret = luna_quiesce_locked();
	if (ret)
		goto fail;
	stage = "initial power request";
	ret = hg1_optics_request_power_locked();
	if (ret)
		goto fail;
	stage = "cold calibration";
	ret = hg1_seq_cold_init(&hg1_opt.sequence, hg1_opt.parameters,
			       sizeof(hg1_opt.parameters), &timeout);
	if (ret)
		goto fail;
	stage = "post-cold calibration";
	ret = hg1_seq_post_cold_init(&hg1_opt.sequence, hg1_opt.parameters,
				    sizeof(hg1_opt.parameters));
	if (ret)
		goto fail;
	stage = "GPON optical admission";
	ret = hg1_optics_arm_service_locked(&power_stayed_high);
	if (ret)
		goto fail;
	hg1_opt.running = true;
	hg1_opt.next_fsu = hg1_opt.next_ddm = hg1_opt.next_event = jiffies;
	hg1_opt.next_bandwidth = jiffies + msecs_to_jiffies(5000);
	luna_resume_poll();
	schedule_delayed_work(&gpon_optical_work, 0);
	return 0;
fail:
	*can_retry = !hg1_optics_stop_locked(ret) &&
		     (power_stayed_high || (ret == -ETIMEDOUT &&
		      hg1_opt.timeout_source == HG1_TIMEOUT_TX_PREPARE));
	hg1_optics_report_timeout(stage, ret);
	return ret;
}

static int hg1_optics_start_locked(void)
{
	const struct firmware *fw;
	bool can_retry;
	u64 deadline;
	int ret;

	lockdep_assert_held(&bosa_lock);
	if (!luna_hg1 || !luna_driver_ready || luna_stopping) return -ENODEV;
	if (hg1_opt.running) return 0; /* Idempotent service reload. */
	if (READ_ONCE(luna_nic_reset_pending)) return -EBUSY;
	if (hg1_opt.error) return hg1_opt.error;
	if (!luna_hg1_rx_staged || !luna_hg1_identity_staged) return -EAGAIN;
	if (hg1_opt.attempted) {
		if (!hg1_optics_restart_allowed())
			return -EPERM;
		/* A clean stop must still have TX power and TX_DISABLE inhibited. */
		ret = hg1_optics_read_tx_locked(true);
		if (ret != 1)
			return ret < 0 ? ret : -EIO;
	}
	ret = request_firmware_direct(&fw, "hg1-rtl8290b.bin", NULL);
	if (ret) return ret;
	ret = fw->size != sizeof(hg1_opt.parameters) ? -EINVAL :
		hg1_seq_startup_validate(fw->data, fw->size, 0);
	if (ret)
		goto release;

	deadline = ktime_get_ns() + 15000000000ULL;
	ret = hg1_optics_start_attempt_locked(fw, deadline, &can_retry);
	/* Keep both attempts within the same budget and calibration snapshot. */
	if (can_retry && hg1_optics_inhibited() && !timer_pending(&gpon_fsm_timer) &&
	    !hg1_optics_budget() && hg1_optics_read_tx_locked(true) == 1) {
		int retry = hg1_optics_start_attempt_locked(fw, deadline, &can_retry);

		pr_info("luna-gpon: HG1 optical cold restart initial=%d result=%d\n", ret, retry);
		if (retry) {
			/* Preserve the first failure and expose the failed retry separately. */
			hg1_opt.retry_error = retry;
			hg1_opt.error = ret;
			luna_optical_init_error = bosa_cal_error = ret;
		} else {
			ret = 0;
		}
	}
release:
	release_firmware(fw);
	if (!ret && hg1_opt.running)
		hg1_optics_recovery_started_locked();
	return ret;
}

#include "luna_hg1_recovery.inc"

static void hg1_optics_cache(const struct hg1_seq_ddmi_result *v)
{
	unsigned i;
	if (v->channels & BIT(RTL8290B_DDMI_TEMPERATURE)) hg1_opt.sample.temperature = v->temperature;
	if (v->channels & BIT(RTL8290B_DDMI_VCC)) hg1_opt.sample.vcc = v->vcc;
	if (v->channels & BIT(RTL8290B_DDMI_BIAS)) hg1_opt.sample.bias = v->bias;
	if (v->channels & BIT(RTL8290B_DDMI_TX_POWER)) hg1_opt.sample.tx_power = v->tx_power;
	if (v->channels & BIT(RTL8290B_DDMI_RX_POWER)) hg1_opt.sample.rx_power = v->rx_power;
	for (i = 0; i < HG1_OPTICS_CHANNELS; i++)
		if (v->channels & BIT(i)) hg1_opt.sampled[i] = jiffies;
	hg1_opt.sample.channels |= v->channels;
	hg1_opt.ddm_cycles++;
}
static unsigned hg1_optics_valid(void)
{
	unsigned i, mask = hg1_opt.running && !hg1_opt.error ? hg1_opt.sample.channels : 0;
	for (i = 0; i < HG1_OPTICS_CHANNELS; i++)
		if (time_after(jiffies, hg1_opt.sampled[i] + msecs_to_jiffies(15000))) mask &= ~BIT(i);
	return mask;
}
static void hg1_optics_publish(void)
{
	unsigned mask = hg1_optics_valid();
	struct gpon_optic_reading v = {};
	if (mask & BIT(RTL8290B_DDMI_TEMPERATURE)) { v.have |= GPON_OPTIC_TEMP; v.temp_256 = hg1_opt.sample.temperature; }
	if (mask & BIT(RTL8290B_DDMI_VCC)) { v.have |= GPON_OPTIC_VCC; v.vcc_100uv = hg1_opt.sample.vcc; }
	if (mask & BIT(RTL8290B_DDMI_BIAS)) { v.have |= GPON_OPTIC_BIAS; v.bias_2ua = hg1_opt.sample.bias; }
	if ((mask & BIT(RTL8290B_DDMI_TX_POWER)) && hg1_opt.sample.tx_power) {
		v.have |= GPON_OPTIC_TX; v.tx_cdbm = gpon_ddm_uw10_to_cdbm(hg1_opt.sample.tx_power);
	}
	if ((mask & BIT(RTL8290B_DDMI_RX_POWER)) && hg1_opt.sample.rx_power) {
		v.have |= GPON_OPTIC_RX; v.rx_cdbm = gpon_ddm_uw10_to_cdbm(hg1_opt.sample.rx_power);
	}
	luna_optic_last = v;
	luna_optic_last_at = jiffies ?: 1;
	if ((v.have & (GPON_OPTIC_RX | GPON_OPTIC_TX)) == (GPON_OPTIC_RX | GPON_OPTIC_TX))
		rtl9602c_eth_omci_set_optical(v.rx_cdbm, v.tx_cdbm);
}
static bool hg1_optics_service_locked(void)
{
	struct hg1_seq_irq_result event;
	struct hg1_seq_ddmi_result sample;
	struct hg1_seq_bandwidth_result bandwidth;
	struct hg1_seq_bandwidth_source capture = {
		.read = hg1_optics_capture_read, .write = hg1_optics_capture_write,
		.pon_mode = 1, .ploam_state = READ_ONCE(gpon_fsm_state),
	};
	const char *stage = "runtime supervision (DIS admission)";
	int ret;

	lockdep_assert_held(&bosa_lock);
	hg1_optics_worker_runs++;
	if (!hg1_opt.running)
		return hg1_optics_recovery_service_locked();
	/* A failed NIC reset releases bosa_lock but retains ownership of its
	 * hardware. Leave a durable clear pending until reset_end resumes it. */
	if (READ_ONCE(luna_nic_reset_pending) || READ_ONCE(luna_dis_inhibit)) {
		memset(&hg1_opt.ddmi, 0, sizeof(hg1_opt.ddmi));
		return true;
	}
	if (READ_ONCE(luna_dis_pin_pending)) {
		bool power_stayed_high = false;

		memset(&hg1_opt.ddmi, 0, sizeof(hg1_opt.ddmi));
		/* Reopen only after durable operator clearance. Keep the same RX
		 * power rail and optical calibration through the transition. */
		hg1_opt.deadline = ktime_get_ns() + 15000000000ULL;
		ret = luna_quiesce_locked();
		if (ret)
			goto fail;
		luna_hg1_optics_ready = false;
		bosa_laser_up = 0;
		gpon_hold = laser_off = skip_bosa = true;
		luna_ploam_cfg_live.hold = true;
		ret = hg1_optics_arm_service_locked(&power_stayed_high);
		luna_resume_poll();
		if (ret)
			goto fail;
		return true;
	}

	hg1_opt.deadline = ktime_get_ns() + 8000000000ULL;
	if (capture.ploam_state != 5) hg1_opt.o5_since = 0;
	else if (!hg1_opt.o5_since) hg1_opt.o5_since = jiffies ?: 1;
	if (time_after_eq(jiffies, hg1_opt.next_event)) {
		stage = "runtime supervision (event poll)";
		ret = hg1_seq_irq_service(&hg1_opt.sequence, hg1_opt.parameters,
					 sizeof(hg1_opt.parameters), false, &event);
		if (ret) goto fail;
		hg1_opt.event_cycles++;
		hg1_opt.next_event = jiffies + msecs_to_jiffies(100);
	}
	if (hg1_opt.sequence.fsu_pending && time_after_eq(jiffies, hg1_opt.next_fsu)) {
		stage = "runtime supervision (FSU)";
		ret = hg1_seq_fsu_check(&hg1_opt.sequence, hg1_opt.parameters, sizeof(hg1_opt.parameters));
		if (hg1_opt.sequence.error) { ret = hg1_opt.sequence.error; goto fail; }
		if (ret && ret != -EAGAIN) goto fail;
		if (ret && hg1_opt.o5_since && time_after(jiffies, hg1_opt.o5_since + msecs_to_jiffies(30000))) {
			ret = hg1_optics_timeout(HG1_TIMEOUT_FSU, 0);
			goto fail;
		}
		hg1_opt.next_fsu = jiffies + msecs_to_jiffies(10 * hg1_opt.sequence.fsu_interval_stock_ticks);
	}
	if (!hg1_opt.sequence.fsu_pending && time_after_eq(jiffies, hg1_opt.next_bandwidth)) {
		stage = "runtime supervision (bandwidth)";
		ret = hg1_seq_bandwidth_service(&hg1_opt.sequence, hg1_opt.parameters,
				 sizeof(hg1_opt.parameters), &capture, &bandwidth);
		/* Empty/overflowed captures are incomplete measurements, not bus faults. */
		if (ret && ret != -ENODATA && ret != -ERANGE && ret != -EOVERFLOW) goto fail;
		if (hg1_opt.sequence.error) { ret = hg1_opt.sequence.error; goto fail; }
		if (!ret && bandwidth.captured) hg1_opt.bandwidth_cycles++;
		hg1_opt.next_bandwidth = jiffies + msecs_to_jiffies(5000);
	}
	/* Stock starts its DDMI worker while FSU is still pending. The cycle
	 * keeps its own busy/ERC checks; a sample does not complete FSU. */
	if (time_after_eq(jiffies, hg1_opt.next_ddm)) {
		struct hg1_ddmi_guard guard = { .late = hg1_optics_ddmi_late };
		u64 started;

		/* Keep the existing per-poll deadline. A full RX measurement
		 * includes sixty conversions and may span multiple polls.
		 * Release the owner lock between slices so events can run. */
		if (hg1_opt.ddmi.active && time_after_eq(jiffies, hg1_opt.ddmi_expires))
			memset(&hg1_opt.ddmi, 0, sizeof(hg1_opt.ddmi));
		if (!hg1_opt.ddmi.active)
			hg1_opt.ddmi_expires = jiffies + msecs_to_jiffies(HG1_DDMI_WINDOW_MS);
		stage = "runtime supervision (DDMI)";
		hg1_opt.ddmi_polling = true;
		started = ktime_get_ns();
		hg1_opt.ddmi_last_check_ns = started;
		hg1_opt.ddmi_max_gap_ns = 0;
		hg1_opt.ddmi_finish_checks = 0;
		hg1_opt.sequence.ddmi_guard = &guard;
		ret = hg1_seq_ddmi_step(&hg1_opt.sequence, hg1_opt.parameters,
					sizeof(hg1_opt.parameters), &hg1_opt.ddmi,
					HG1_DDMI_RX_PER_POLL, &sample);
		hg1_opt.sequence.ddmi_guard = NULL;
		hg1_opt.ddmi_polling = false;
		hg1_opt.ddmi_poll_ns = ktime_get_ns() - started;
		if (hg1_opt.sequence.error) {
			ret = hg1_opt.sequence.error;
			goto fail;
		}
		if (ret == -ESTALE) {
			memset(&hg1_opt.ddmi, 0, sizeof(hg1_opt.ddmi));
			hg1_opt.ddmi_last_deferred_ns = hg1_opt.ddmi_poll_ns;
			hg1_opt.ddmi_deferred++;
		} else if (ret && ret != -EAGAIN && ret != -EINPROGRESS) {
			goto fail;
		}
		if (!ret && time_before(jiffies, hg1_opt.ddmi_expires))
			hg1_optics_cache(&sample);
		if (ret != -EINPROGRESS)
			hg1_opt.next_ddm = jiffies + msecs_to_jiffies(3000);
	}
	hg1_optics_publish();
	return true;
fail:
	{
		int stop_rc = hg1_optics_stop_locked(ret);

		hg1_optics_recovery_fault_locked(ret, stop_rc);
	}
	hg1_optics_report_timeout(stage, ret);
	pr_err("luna-gpon: HG1 optical supervision stopped: %d\n", ret);
	return hg1_recovery.pending;
}
static int hg1_optics_show(struct seq_file *s, void *unused)
{
	unsigned i, valid, clock;
	mutex_lock(&bosa_lock);
	valid = hg1_optics_valid();
	clock = hg1_ddmi_clock_khz();
	seq_printf(s, "{\"schema\":1,\"attempted\":%u,\"running\":%u,\"error\":%d,\"retry_error\":%d,"
		"\"restart_allowed\":%u,\"cold_configured\":%u,\"post_cold_configured\":%u,"
		"\"fsu_pending\":%u,"
		"\"supervision\":\"polled\",\"valid_channels\":%u,\"temperature_q8\":%d,"
		"\"vcc_100uv\":%d,\"bias_2ua\":%d,\"tx_power_01uw\":%u,\"rx_power_01uw\":%u,"
		"\"tx_cdbm\":%d,\"rx_cdbm\":%d,\"worker_runs\":%u,\"event_cycles\":%u,"
		"\"bandwidth_cycles\":%u,\"ddm_cycles\":%u,\"age_ms\":[",
		hg1_opt.attempted, hg1_opt.running, hg1_opt.error, hg1_opt.retry_error,
		hg1_optics_restart_allowed(),
		hg1_opt.sequence.cold_configured, hg1_opt.sequence.post_cold_configured,
		hg1_opt.sequence.fsu_pending, valid, hg1_opt.sample.temperature,
		hg1_opt.sample.vcc, hg1_opt.sample.bias, hg1_opt.sample.tx_power, hg1_opt.sample.rx_power,
		hg1_opt.sample.tx_power ? gpon_ddm_uw10_to_cdbm(hg1_opt.sample.tx_power) : 0,
		hg1_opt.sample.rx_power ? gpon_ddm_uw10_to_cdbm(hg1_opt.sample.rx_power) : 0,
		hg1_optics_worker_runs, hg1_opt.event_cycles, hg1_opt.bandwidth_cycles,
		hg1_opt.ddm_cycles);
	for (i = 0; i < HG1_OPTICS_CHANNELS; i++) {
		if (i) seq_putc(s, ',');
		if (valid & BIT(i)) seq_printf(s, "%u", jiffies_to_msecs(jiffies - hg1_opt.sampled[i]));
		else seq_puts(s, "null");
	}
	seq_printf(s, "],\"ddmi_i2c\":{\"fast_enabled\":%u,\"fast_failed\":%u,"
		   "\"profile_khz\":%u,\"temperature_reads\":%llu,\"fast_reads\":%llu,"
		   "\"temperature_ns\":%llu,\"poll_ns\":%llu,\"max_gap_ns\":%llu,\"deferred\":%u,\"last_deferred_ns\":%llu},",
		   clock != 50, hg1_ddmi_fast_failed, clock, hg1_opt.ddmi_temperature_reads,
		   hg1_opt.ddmi_fast_reads, hg1_opt.ddmi_temperature_ns,
		   hg1_opt.ddmi_poll_ns, hg1_opt.ddmi_max_gap_ns, hg1_opt.ddmi_deferred,
		   hg1_opt.ddmi_last_deferred_ns);
	hg1_optics_recovery_show_locked(s);
	seq_puts(s, "}\n");
	mutex_unlock(&bosa_lock);
	return 0;
}
static int hg1_optics_set(const char *value, const struct kernel_param *kp)
{
	int ret;
	if (!sysfs_streq(value, "start") && !sysfs_streq(value, "stop") &&
	    !sysfs_streq(value, "recover") && !sysfs_streq(value, "automatic") &&
	    !sysfs_streq(value, "manual")) return -EINVAL;
	mutex_lock(&bosa_lock);
	if (!luna_hg1 || !luna_driver_ready || luna_stopping) ret = -ENODEV;
	else if (sysfs_streq(value, "start")) ret = hg1_optics_start_locked();
	else if (sysfs_streq(value, "recover")) ret = hg1_optics_recover_locked(false);
	else if (sysfs_streq(value, "automatic") || sysfs_streq(value, "manual")) {
		hg1_recovery.automatic = sysfs_streq(value, "automatic");
		if (!hg1_recovery.automatic)
			hg1_optics_recovery_cancel_locked();
		ret = 0;
	}
	else ret = hg1_optics_stop_mode_locked(0, true);
	mutex_unlock(&bosa_lock);
	return ret;
}
static const struct kernel_param_ops hg1_optics_ops = { .set = hg1_optics_set };
module_param_cb(hg1_optics, &hg1_optics_ops, NULL, 0200);
MODULE_PARM_DESC(hg1_optics, "Per-unit optical owner: start, stop, recover, automatic or manual");
#endif
