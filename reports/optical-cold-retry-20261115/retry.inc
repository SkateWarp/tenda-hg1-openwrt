/* RAM diagnostic. Confirm the stopped state before repeating cold setup. */
static int hg1_ram_retry_late_locked(void)
{
	int original, power, ret;

	lockdep_assert_held(&bosa_lock);
	if (hg1_ram_retry_used)
		return -EALREADY;
	if (!hg1_ram_retry_eligible || hg1_opt.error != -EIO ||
	    !hg1_opt.attempted || hg1_opt.running || !hg1_optics_inhibited() ||
	    luna_stopping || timer_pending(&gpon_fsm_timer))
		return -EPERM;
	if (!luna_hg1_rx_staged || !luna_hg1_identity_staged)
		return -EAGAIN;

	power = hg1_optics_read_tx_locked(true);
	if (power != 1)
		return power < 0 ? power : -EIO;

	original = hg1_opt.error;
	hg1_ram_retry_used = true;
	hg1_ram_retry_eligible = false;
	hg1_opt.error = 0;
	ret = hg1_optics_start_locked();
	if (ret) {
		/* A failed startup has run its shutdown path, or exited before I/O. */
		hg1_opt.error = original;
		luna_optical_init_error = bosa_cal_error = original;
	}
	pr_info("luna-gpon: HG1 RAM cold retry original=%d result=%d retained=%d\n",
		original, ret, hg1_opt.error);
	return ret ? original : 0;
}

