// SPDX-License-Identifier: GPL-2.0-only
/* This transition is serialized by the Luna optical lock. */
static int luna_dis_rx_only_locked(void)
{
	int ret = luna_gpio_drive(laser_tx_dis, true, "TX_DISABLE receive-only");

	if (ret)
		return ret;
	if (!READ_ONCE(luna_activation_ready))
		luna_dis_rx_begin();
	WRITE_ONCE(luna_activation_ready, true);
	return 0;
}

static int luna_activate_locked(bool identity_changed)
{
	struct gpon_range_request request = {
		.identity_defined = gpon_sn_is_set(gpon_sn_bytes),
		.identity_changed = identity_changed,
		.ranging_now = luna_activation_ready,
		.activation_wanted = !gpon_hold && (!luna_hg1 || luna_hg1_optics_ready),
		.laser_wanted = !laser_off && !skip_bosa,
	};
	struct gpon_range_action action;
	u8 nomsg[12];
	int ret;

	/* A failed MAC reset can release bosa_lock while hardware and its DMA
	 * ownership remain unresolved. Only a completed MAC start clears it. */
	if (READ_ONCE(luna_nic_reset_pending))
		return -EBUSY;
	/* The user has enabled the receiver, but the operator's DIS still
	 * controls the transmitter. Keep it parked across identity reloads. */
	if (luna_hg1 && luna_hg1_optics_ready && READ_ONCE(luna_dis_inhibit))
		return luna_dis_rx_only_locked();
	gpon_range_plan(&request, &action);
	if (!action.program) {
		if (action.quiesce) {
			ret = luna_quiesce_locked();
			if (ret)
				return ret;
		}
		return action.result;
	}
	ret = luna_quiesce_locked();
	if (ret)
		goto fail;
#ifdef CONFIG_LUNA_HG1_OPTICS
	if (luna_hg1)
		ret = hg1_optics_check_tx_locked(true);
	else
#endif
	{
		ret = luna_gpio_drive(laser_tx_pwr, false, "laser TX power");
		if (ret)
			goto fail;
		if (bosa_regs_live())
			ret = bosa_laser_up ? 0 : -ENODEV;
		else if (!optics_self_managed)
			ret = luna_gn_calibrate_locked();
	}
	if (ret)
		goto fail;
	gpon_apply_identity_change();
#ifdef CONFIG_LUNA_HG1_OPTICS
	if (luna_hg1) {
		ret = hg1_optics_check_tx_locked(true);
		if (ret)
			goto fail;
	}
#endif
	/* US remains disabled while the checked physical inhibit is released. The
	 * timer is stopped until the complete arming sequence has finished. */
	ret = luna_hg1 ? luna_dis_release_pin() :
		luna_gpio_drive(laser_tx_dis, false, "TX_DISABLE release");
	if (ret)
		goto fail;
#ifdef CONFIG_LUNA_HG1_OPTICS
	if (luna_hg1) {
		ret = hg1_optics_check_tx_locked(false);
		if (ret)
			goto fail;
		if (!luna_dis_tx_verified()) {
			ret = -EIO;
			goto fail;
		}
	}
#endif
	WRITE_ONCE(luna_activation_ready, true);
	gpon_wr_us_protected(GPON_GTC_US_CFG,
		GPON_US_CFG_VAL | (force_laser ? BIT(15) : 0));
	gpon_wr(GPON_GTC_US_PLOAM_CFG,
		GPON_US_PLM_CRC_GEN_EN | GPON_US_PLM_ONUID_OVRD);
	gpon_set_us_start(true);
	memset(nomsg, 0xaa, sizeof(nomsg));
	nomsg[0] = 0xff;
	nomsg[1] = 0x04;
	gpon_send_cpu_ploam(PLM_US_QUEUE_NOMSG, nomsg);
	if (datapath_rearm)
		gpon_us_feed_rearm();
	bosa_cal_error = 0;
	luna_optical_init_error = 0;
	return 0;
fail:
	/* An arriving DIS can validly reassert the pin between release and its
	 * readback. Keep reception live if the digital interlock succeeded. */
	if (luna_hg1 && (ret == -EPERM || ret == -EIO) &&
	    READ_ONCE(luna_dis_inhibit) && !READ_ONCE(luna_loss_fault))
		return luna_dis_rx_only_locked();
	/* Reached only after an optical operation, never an identity/hold refusal. */
	luna_optical_init_error = ret;
	bosa_cal_error = ret;
	/* A release failure can leave the pin at an uncertain level. Re-inhibit,
	 * preserving the original error and reporting an independent inhibit error. */
	if (luna_quiesce_locked())
		pr_err("luna-gpon: optical activation failed and shutdown remains incomplete\n");
	return ret;
}
