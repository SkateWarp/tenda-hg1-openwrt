/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Luna I2C register transactions. Normal BOSA transfers hold bosa_lock.
 * See tools/tenda-hg1/I2C-RECOVERY.md for evidence and hardware limits. */
#define I2C_XACT_SETTLE_US 600u
/* Divide 31.25 MHz by 313 to stay within Standard-mode. */
#define HG1_DDMI_I2C_DIVIDER 312u
#define HG1_DDMI_I2C_SETTLE_US 350u

/* A timed-out predecessor may still own the transfer registers. Route the
 * bus before waiting, then leave CONFIG/ADR/WD/CMD untouched until idle.
 * NACK is a previous result, not a reason to call an idle controller busy.
 * No command is cancelled or replayed here. */
static int i2c_wait_idle(u32 ind_cmd, u32 *cmd_out)
{
	unsigned int i;

	for (i = 0; i <= I2C_BUSY_POLL_MAX; i++) {
		u32 cmd = sw_rd(ind_cmd);

		if (cmd_out)
			*cmd_out = cmd;
		if (!(cmd & (I2C_CMD_EN | I2C_CMD_BUSY)))
			return 0;
		if (i < I2C_BUSY_POLL_MAX)
			udelay(10);
	}
	return -EBUSY;
}

static int i2c_wait_done(u32 ind_cmd, u32 *cmd_out, unsigned int settle_us)
{
	bool nacked = false;
	int i;

	/* sleep through the transfer: a 50 kHz read is ~0.8 ms, and spinning it
	 * cost ~3% CPU on the 50 ms laser-maintenance loop */
	usleep_range(settle_us, settle_us + 100);
	/* Sample after the last delay as well; no extra delay is added. */
	for (i = 0; i <= I2C_BUSY_POLL_MAX; i++) {
		u32 cmd = sw_rd(ind_cmd);

		if (cmd_out)
			*cmd_out = cmd;
		nacked |= !!(cmd & I2C_CMD_NACK);
		if (!(cmd & (I2C_CMD_EN | I2C_CMD_BUSY)))
			return nacked ? -EIO : 0;
		if (i < I2C_BUSY_POLL_MAX)
			udelay(10);
	}
	return -ETIMEDOUT;
}


static int bosa_i2c_read8_timed(u8 slave, u8 reg, unsigned int divider,
			       unsigned int settle_us)
{
	u32 cfg, pad_off = SOC_IO_MODE_EN;	/* per-chip: gpon_swc_map */
	u32 bus_off = bosa_i2c_bus * I2C_BUS_STRIDE;
	u32 i2c_pad = IO_I2C_EN_BUS0 + bosa_i2c_bus;
	u32 cfg_off = I2C_CONFIG0 + bus_off;
	u32 ind_adr = I2C_IND_ADR + bus_off;
	u32 ind_cmd = I2C_IND_CMD + bus_off;
	u32 ind_rd  = I2C_IND_RD + bus_off;
	int ret;

	lockdep_assert_held(&bosa_lock);

	/* Route I2C bus 0 to its pads. I2C_EN is a 2-bit field (one bit per bus)
	 * whose position MOVES: [14:13] on the 9602C/9607C, [12:11] on the
	 * 9603CVD. Writing bit 13 on a 9603CVD hits SLIC_ISI_EN, not I2C. */
	sw_field(pad_off, i2c_pad, i2c_pad, 1);
	ret = i2c_wait_idle(ind_cmd, NULL);
	if (ret)
		goto restore_pad;

	/* CONFIG: slave addr, 8-bit reg-addr + 8-bit data, the existing divider. Preserve the
	 * electrical bits (open-drain / mode / delays) already programmed. */
	cfg = sw_rd(cfg_off);
	cfg &= ~((((1u << 7) - 1) << I2C_CFG_DEV_ID_LSB) |
		 (0x3u << I2C_CFG_AW_LSB) | (0x3u << I2C_CFG_DW_LSB) |
		 (0x3ffu << I2C_CFG_CLKDIV_LSB));
	cfg |= ((u32)(slave & 0x7f) << I2C_CFG_DEV_ID_LSB) |
	       (divider << I2C_CFG_CLKDIV_LSB);
	sw_wr(cfg_off, cfg);

	sw_wr(ind_adr, reg);
	sw_wr(ind_cmd, I2C_CMD_EN);			/* RW_EN=0 -> read */

	ret = i2c_wait_done(ind_cmd, NULL, settle_us);
	if (!ret)
		ret = (int)(sw_rd(ind_rd) & 0xff);

restore_pad:
	/* Reconnect the shared optical-SD pad so optic_los stays live (see
	 * bosa_i2c_restore_pad). */
	if (bosa_i2c_restore_pad)
		sw_field(pad_off, i2c_pad, i2c_pad, 0);
	return ret;
}


static int bosa_i2c_read8(u8 slave, u8 reg)
{
	return bosa_i2c_read8_timed(slave, reg, I2C_CLKDIV_50K, I2C_XACT_SETTLE_US);
}

#ifdef CONFIG_LUNA_HG1_OPTICS
static int bosa_i2c_read_hg1_page3(unsigned int reg, unsigned int khz)
{
	u8 address = reg & 0xff;
	unsigned int divider;

	/* Each divider stays within the requested I2C rate. Allow about
	 * one byte-read's wire time before the first status check.
	 */
	switch (khz) {
	case 100:
		return bosa_i2c_read8_timed(0x55, address, HG1_DDMI_I2C_DIVIDER,
					   HG1_DDMI_I2C_SETTLE_US);
	case 400:
		return bosa_i2c_read8_timed(0x55, address, 78, 100);
	case 1000:
		divider = 31;
		break;
	case 1008:
		/* Stock RTL8290B's nominal 1 MHz request selects this divider. */
		divider = 30;
		break;
	case 1116:
		divider = 27;
		break;
	case 1250:
		divider = 24;
		break;
	default:
		return -EINVAL;
	}
	return bosa_i2c_read8_timed(0x55, address, divider, 50);
}
#endif

static int i2c_rd_bus(int bus, u8 slave, u8 reg, u32 *cmd_out)
{
	/* Per-bus stride off the chip's OWN indirect block. Every ...
	 * dev/MEASURED-luna_gpon.c.md sec 74. */
	u32 cfg_off = I2C_CONFIG0 + bus * I2C_BUS_STRIDE;
	u32 ind_adr = I2C_IND_ADR + bus * I2C_BUS_STRIDE;
	u32 ind_cmd = I2C_IND_CMD + bus * I2C_BUS_STRIDE;
	u32 ind_rd  = I2C_IND_RD  + bus * I2C_BUS_STRIDE;
	int ret;
	u32 cfg, cmd = 0;

	lockdep_assert_held(&bosa_lock);
	/* The diagnostic scan deliberately leaves the selected pads routed,
	 * preserving its existing policy. Normal transfers restore conditionally. */
	sw_field(SOC_IO_MODE_EN, IO_I2C_EN_BUS0 + bus, IO_I2C_EN_BUS0 + bus, 1);
	ret = i2c_wait_idle(ind_cmd, cmd_out);
	if (ret)
		return ret;
	cfg = sw_rd(cfg_off);
	cfg &= ~((((1u << 7) - 1) << I2C_CFG_DEV_ID_LSB) |
		 (0x3u << I2C_CFG_AW_LSB) | (0x3u << I2C_CFG_DW_LSB) |
		 (0x3ffu << I2C_CFG_CLKDIV_LSB));
	cfg |= ((u32)(slave & 0x7f) << I2C_CFG_DEV_ID_LSB) |
	       (I2C_CLKDIV_50K << I2C_CFG_CLKDIV_LSB);
	sw_wr(cfg_off, cfg);
	sw_wr(ind_adr, reg);
	sw_wr(ind_cmd, I2C_CMD_EN);				/* read */
	ret = i2c_wait_done(ind_cmd, &cmd, I2C_XACT_SETTLE_US);
	if (!ret)
		ret = (int)(sw_rd(ind_rd) & 0xff);
	if (cmd_out)
		*cmd_out = cmd;
	return ret;
}


static int bosa_i2c_write_raw(u8 slave, u8 reg, u8 val)
{
	u32 cfg, bus_off = bosa_i2c_bus * I2C_BUS_STRIDE;
	int ret;


	lockdep_assert_held(&bosa_lock);

	sw_field(SOC_IO_MODE_EN, IO_I2C_EN_BUS0 + bosa_i2c_bus, IO_I2C_EN_BUS0 + bosa_i2c_bus, 1);
	ret = i2c_wait_idle(I2C_IND_CMD + bus_off, NULL);
	if (ret)
		goto restore_pad;

	cfg = sw_rd(I2C_CONFIG0 + bus_off);
	cfg &= ~((((1u << 7) - 1) << I2C_CFG_DEV_ID_LSB) |
		 (0x3u << I2C_CFG_AW_LSB) | (0x3u << I2C_CFG_DW_LSB) |
		 (0x3ffu << I2C_CFG_CLKDIV_LSB));
	cfg |= ((u32)(slave & 0x7f) << I2C_CFG_DEV_ID_LSB) |
	       (I2C_CLKDIV_50K << I2C_CFG_CLKDIV_LSB);
	sw_wr(I2C_CONFIG0 + bus_off, cfg);

	sw_wr(I2C_IND_ADR + bus_off, reg);
	sw_wr(I2C_IND_WD + bus_off, val);
	sw_wr(I2C_IND_CMD + bus_off, I2C_CMD_EN | I2C_CMD_RW_WR);

	ret = i2c_wait_done(I2C_IND_CMD + bus_off, NULL, I2C_XACT_SETTLE_US);

restore_pad:
	/* Reconnect the shared optical-SD pad so optic_los stays live (see
	 * bosa_i2c_restore_pad). */
	if (bosa_i2c_restore_pad)
		sw_field(SOC_IO_MODE_EN, IO_I2C_EN_BUS0 + bosa_i2c_bus,
			 IO_I2C_EN_BUS0 + bosa_i2c_bus, 0);
	return ret;
}
