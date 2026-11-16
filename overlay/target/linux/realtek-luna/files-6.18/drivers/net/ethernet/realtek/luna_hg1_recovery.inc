/* SPDX-License-Identifier: GPL-2.0-only */
/* Full cold recovery under bosa_lock, scheduled by the existing optical worker. */
#define HG1_RECOVERY_DELAY_NS (5ULL * 1000000000ULL)
#define HG1_RECOVERY_WINDOW_NS (600ULL * 1000000000ULL)
#define HG1_RECOVERY_AUTO_MAX 2

enum hg1_recovery_state {
	HG1_RECOVERY_IDLE, HG1_RECOVERY_PENDING, HG1_RECOVERY_RUNNING,
	HG1_RECOVERY_RECOVERED, HG1_RECOVERY_FAILED, HG1_RECOVERY_CANCELLED,
	HG1_RECOVERY_EXHAUSTED, HG1_RECOVERY_BLOCKED,
};

/* The cold attempt clears hg1_opt. History and rate accounting outlive it. */
static struct {
	bool automatic, pending, config_changed;
	enum hg1_recovery_state state;
	int first_error, last_error, last_result, stop_error;
	u32 attempts, successes, automatic_attempts;
	u64 due, auto_at[HG1_RECOVERY_AUTO_MAX];
	unsigned int auto_next, auto_count;
} hg1_recovery;

static unsigned int hg1_optics_recovery_remaining_locked(u64 now)
{
	unsigned int i, used = 0;

	for (i = 0; i < hg1_recovery.auto_count; i++)
		if (now - hg1_recovery.auto_at[i] < HG1_RECOVERY_WINDOW_NS)
			used++;
	return HG1_RECOVERY_AUTO_MAX - used;
}

static void hg1_optics_recovery_cancel_locked(void)
{
	if (hg1_recovery.pending)
		hg1_recovery.state = HG1_RECOVERY_CANCELLED;
	hg1_recovery.pending = false;
}

static void hg1_optics_config_changed_locked(void)
{
	lockdep_assert_held(&bosa_lock);
	hg1_optics_recovery_cancel_locked();
	if (hg1_opt.attempted)
		hg1_recovery.config_changed = true;
}

static void hg1_optics_recovery_stopped_locked(int error)
{
	hg1_recovery.stop_error = error;
	if (error)
		hg1_recovery.state = HG1_RECOVERY_BLOCKED;
}

static void hg1_optics_recovery_started_locked(void)
{
	hg1_recovery.config_changed = false;
	hg1_optics_recovery_cancel_locked();
}

/* Cached eligibility only. Every request rechecks live inhibition, retirement,
 * staged identity and the complete unchanged calibration before cold reset. */
static bool hg1_optics_recovery_allowed_locked(void)
{
	return luna_hg1 && hg1_opt.attempted && !hg1_opt.running && hg1_opt.error &&
	       !hg1_recovery.config_changed && luna_driver_ready &&
	       !luna_stopping && !READ_ONCE(luna_nic_reset_pending) &&
	       luna_hg1_identity_staged && luna_hg1_rx_staged;
}

static bool hg1_optics_recovery_bus_fault_locked(int error)
{
	if (hg1_opt.sequence.error != error || hg1_opt.map.error != error)
		return false;
	switch (error) {
	case -EIO: case -ENXIO: case -EBUSY: case -EAGAIN:
		return true;
	case -ETIMEDOUT:
		return hg1_opt.timeout_source == HG1_TIMEOUT_I2C_READ ||
		       hg1_opt.timeout_source == HG1_TIMEOUT_I2C_WRITE;
	default:
		return false;
	}
}

static void hg1_optics_recovery_fault_locked(int error, int stop_error)
{
	if (!hg1_recovery.first_error)
		hg1_recovery.first_error = error;
	hg1_recovery.last_error = error;
	if (stop_error || !hg1_optics_recovery_allowed_locked()) {
		hg1_recovery.state = HG1_RECOVERY_BLOCKED;
		return;
	}
	hg1_recovery.state = HG1_RECOVERY_FAILED;
	if (!hg1_recovery.automatic || !hg1_optics_recovery_bus_fault_locked(error))
		return;
	if (!hg1_optics_recovery_remaining_locked(ktime_get_ns())) {
		hg1_recovery.state = HG1_RECOVERY_EXHAUSTED;
		return;
	}
	hg1_recovery.due = ktime_get_ns() + HG1_RECOVERY_DELAY_NS;
	hg1_recovery.pending = true;
	hg1_recovery.state = HG1_RECOVERY_PENDING;
}

static int hg1_optics_recover_locked(bool automatic)
{
	const struct firmware *fw = NULL;
	bool can_retry;
	u64 deadline;
	int ret, power;

	lockdep_assert_held(&bosa_lock);
	if (hg1_opt.running)
		return 0;
	hg1_optics_recovery_cancel_locked();
	if (!hg1_optics_recovery_allowed_locked()) {
		hg1_recovery.state = HG1_RECOVERY_BLOCKED;
		hg1_recovery.last_result = -EPERM;
		return -EPERM;
	}
	if (automatic && (hg1_recovery.stop_error || !hg1_recovery.automatic ||
	    !hg1_optics_recovery_remaining_locked(ktime_get_ns())))
		return -EAGAIN;
	hg1_recovery.state = HG1_RECOVERY_RUNNING;
	if (!hg1_recovery.first_error)
		hg1_recovery.first_error = hg1_opt.error;
	hg1_recovery.last_error = hg1_opt.error;
	/* No error is cleared during preflight. Even a missing file leaves the
	 * original fault latched and all samples unavailable. */
	ret = request_firmware_direct(&fw, "hg1-rtl8290b.bin", NULL);
	if (ret)
		goto out;
	ret = fw->size != sizeof(hg1_opt.parameters) ? -EINVAL :
		hg1_seq_startup_validate(fw->data, fw->size, 0);
	if (ret)
		goto out;
	if (memcmp(fw->data, hg1_opt.parameters, sizeof(hg1_opt.parameters))) {
		ret = -ESTALE;
		goto out;
	}
	ret = hg1_optics_stop_locked(hg1_opt.error);
	if (ret)
		goto out;
	if (!hg1_optics_inhibited() || !luna_upstream_closed() ||
	    timer_pending(&gpon_fsm_timer) || READ_ONCE(luna_nic_reset_pending)) {
		ret = -EBUSY;
		goto out;
	}
	power = hg1_optics_read_tx_locked(true);
	if (power != 1) {
		ret = power < 0 ? power : -EIO;
		goto out;
	}
	/* Reuse the existing stopped identity-staging contract. Do not erase a
	 * resource obligation if its established retirement checks refuse. */
	ret = luna_data_retire();
	if (ret)
		goto out;
	luna_omci_identity_reset(gpon_sn_bytes);
	gpon_ploam_set_sn(&luna_ploam, gpon_sn_bytes);
	if (automatic) {
		hg1_recovery.auto_at[hg1_recovery.auto_next] = ktime_get_ns();
		hg1_recovery.auto_next = (hg1_recovery.auto_next + 1) % HG1_RECOVERY_AUTO_MAX;
		if (hg1_recovery.auto_count < HG1_RECOVERY_AUTO_MAX)
			hg1_recovery.auto_count++;
		hg1_recovery.automatic_attempts++;
	}
	hg1_recovery.attempts++;
	deadline = ktime_get_ns() + 15000000000ULL;
	ret = hg1_optics_start_attempt_locked(fw, deadline, &can_retry);
	if (can_retry && hg1_optics_inhibited() && !timer_pending(&gpon_fsm_timer) &&
	    !hg1_optics_budget() && hg1_optics_read_tx_locked(true) == 1) {
		int initial = ret;

		ret = hg1_optics_start_attempt_locked(fw, deadline, &can_retry);
		pr_info("luna-gpon: HG1 optical recovery cold restart initial=%d result=%d\n",
			initial, ret);
		if (ret) {
			hg1_opt.retry_error = ret;
			hg1_opt.error = initial;
			luna_optical_init_error = bosa_cal_error = initial;
			ret = initial;
		}
	}
	if (!ret) {
		hg1_optics_recovery_started_locked();
		hg1_recovery.successes++;
	}
out:
	if (fw)
		release_firmware(fw);
	hg1_recovery.last_result = ret;
	hg1_recovery.state = ret ? HG1_RECOVERY_FAILED : HG1_RECOVERY_RECOVERED;
	return ret;
}

static bool hg1_optics_recovery_service_locked(void)
{
	if (!hg1_recovery.pending)
		return false;
	if (luna_stopping || !luna_driver_ready || hg1_recovery.config_changed) {
		hg1_optics_recovery_cancel_locked();
		return false;
	}
	if (ktime_get_ns() < hg1_recovery.due)
		return true;
	hg1_optics_recover_locked(true);
	/* One scheduled request, even when preflight or cold initialization fails. */
	return hg1_opt.running;
}

static void hg1_optics_recovery_show_locked(struct seq_file *s)
{
	static const char *const names[] = {
		"idle", "pending", "recovering", "recovered", "failed", "cancelled",
		"exhausted", "blocked",
	};
	u64 now = ktime_get_ns();
	u32 wait = hg1_recovery.pending && now < hg1_recovery.due ?
		div_u64(hg1_recovery.due - now, NSEC_PER_MSEC) : 0;

	seq_printf(s, "\"recovery\":{\"policy\":\"%s\",\"state\":\"%s\","
		   "\"allowed\":%u,\"pending\":%u,\"first_error\":%d,\"last_error\":%d,"
		   "\"last_result\":%d,\"stop_error\":%d,\"attempts\":%u,\"successes\":%u,"
		   "\"automatic_attempts\":%u,\"auto_remaining\":%u,\"wait_ms\":%u}",
		   hg1_recovery.automatic ? "automatic" : "manual", names[hg1_recovery.state],
		   hg1_optics_recovery_allowed_locked(), hg1_recovery.pending,
		   hg1_recovery.first_error, hg1_recovery.last_error, hg1_recovery.last_result,
		   hg1_recovery.stop_error, hg1_recovery.attempts, hg1_recovery.successes,
		   hg1_recovery.automatic_attempts, hg1_optics_recovery_remaining_locked(now), wait);
}
