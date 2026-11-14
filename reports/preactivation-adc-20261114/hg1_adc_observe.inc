/* Private RAM experiment: one TX sample before readiness, no bus values. */
static struct {
	bool active;
	u64 started;
	unsigned count;
	struct {
		u64 ns;
		unsigned reg;
		char op;
		int rc, power, disable, pdir, ddir;
		u32 select, mode, us, process, gate;
		bool closed;
	} samples[1024];
} hg1_adc;

static int hg1_adc_observe(char op, unsigned reg, int rc)
{
	typeof(hg1_adc.samples[0]) *s;
	if (!hg1_adc.active)
		return rc;
	if (hg1_adc.count == ARRAY_SIZE(hg1_adc.samples))
		return rc ?: -ENOSPC;
	s = &hg1_adc.samples[hg1_adc.count++];
	s->op = op;
	s->reg = reg;
	s->power = gpiod_get_raw_value(laser_tx_pwr);
	s->disable = gpiod_get_raw_value(laser_tx_dis);
	s->pdir = gpiod_get_direction(laser_tx_pwr);
	s->ddir = gpiod_get_direction(laser_tx_dis);
	s->select = sw_rd(SOC_IO_GPIO_EN);
	s->mode = sw_rd(SOC_IO_MODE_EN);
	s->us = gpon_rd(GPON_GTC_US_CFG);
	s->process = gpon_rd(GPON_GTC_US_PROC_MODE);
	s->gate = pi_rd(PI_PONIP_CTL_US);
	s->ns = ktime_get_ns() - hg1_adc.started;
	s->closed = (s->power == 0 || s->power == 1) && s->disable == 1 &&
		s->pdir == 0 && s->ddir == 0 &&
		(s->select & (BIT(0) | BIT(13))) == (BIT(0) | BIT(13)) &&
		s->mode == 0x01024040 && s->us == GPON_US_CFG_BEN_POLAR &&
		!(s->process & BIT(0)) && !(s->gate & BIT(0)) &&
		gpon_hold && laser_off && skip_bosa &&
		!luna_hg1_optics_ready && !luna_activation_ready && !bosa_laser_up;
	s->rc = rc ?: (s->closed ? 0 : -EPERM);
	return s->rc;
}

static int hg1_adc_probe(void)
{
	u32 ignored_power;
	unsigned i;
	int ret;
	lockdep_assert_held(&bosa_lock);
	/* This is reached only once, inside the existing attempted latch. */
	hg1_adc.active = true;
	hg1_adc.started = ktime_get_ns();
	ret = hg1_adc_observe('b', 0, hg1_optics_budget());
	if (!ret)
		ret = hg1_seq_tx_power_refresh(&hg1_opt.sequence, hg1_opt.parameters,
					      sizeof(hg1_opt.parameters), &ignored_power);
	ret = hg1_adc_observe('e', 0, ret ?: hg1_optics_budget());
	hg1_adc.active = false;
	/* Printing cannot perturb acquisition. Keep all boundaries in RAM;
	 * report ADC commands/waits, transitions and errors, not measured data. */
	for (i = 0; i < hg1_adc.count; i++) {
		const typeof(hg1_adc.samples[0]) *s = &hg1_adc.samples[i];
		if (i && i + 1 < hg1_adc.count && s->reg != 0x212 &&
		    s->op != 'd' && s->op != 'D' && !s->rc &&
		    s->power == hg1_adc.samples[i - 1].power)
			continue;
		pr_info("luna-gpon: RAM ADC sample=%u ns=%llu op=%c reg=%x power=%d disable=%d pdir=%d ddir=%d select=%08x mode=%08x us=%08x process=%08x gate=%08x closed=%u rc=%d\n",
			i, (unsigned long long)s->ns, s->op, s->reg, s->power,
			s->disable, s->pdir, s->ddir, s->select, s->mode, s->us,
			s->process, s->gate, (unsigned)s->closed, s->rc);
	}
	pr_info("luna-gpon: RAM ADC complete boundaries=%u rc=%d\n", hg1_adc.count, ret);
	return ret;
}
