// SPDX-License-Identifier: GPL-2.0-only
/* RTL8290B parameter loading and optical startup phases.
 * Portable adaptation of the independently maintained rtl9602c-linux native
 * implementation. Polling/delays use bounded owner callbacks. No Linux worker,
 * IRQ registration or live config reload is included. The owner supplies
 * exclusive SDK bandwidth capture callbacks.
 * See tools/tenda-hg1/reports/calibration-sequence-source.json for provenance.
 */

#include "hg1_optics_sequence.h"

/* Port adapter: callbacks only; sleep failures stop the attempt immediately. */
static void hg1_delay(struct hg1_seq_startup *start, unsigned low, unsigned high)
{
 int err;
 if(start->error) return;
 err=start->map->bus.delay_us(start->map->bus.context,low,high);
 if(err) start->map->error=start->error=err<0?err:-EIO;
}

#define RTL8290B_FILE_MIN_SIZE	RTL8290B_PARAMETER_BYTES
#define RTL8290B_ANALOG_OFFSET	1400

struct hg1_seq_field {
	u16 reg;
	u8 mask;
	u8 parameter;
	u16 limit;
};

/* Parameter offsets are relative to file byte 1400; limits are exclusive. */
static const struct hg1_seq_field hg1_seq_tx_front[] = {
	{ 0x22f, 0x20, 16, 2 }, /* Input polarity */
	{ 0x22f, 0x10, 17, 2 }, /* Output polarity */
	{ 0x22f, 0xc0, 8, 4 },  /* Interface */
	{ 0x228, 0x08, 91, 2 }, /* DCD calibration */
};

static const struct hg1_seq_field hg1_seq_tx_main[] = {
	{ 0x231, 0x08, 4, 2 },  /* Bleed N */
	{ 0x231, 0x04, 5, 2 },  /* Bleed P */
	{ 0x234, 0x80, 6, 2 },  /* Back termination enable */
	{ 0x234, 0x7e, 7, 64 }, /* Back termination */
	{ 0x233, 0x01, 9, 2 },  /* Input type */
	{ 0x232, 0x03, 10, 4 }, /* Internal RLPN */
	{ 0x233, 0x04, 11, 2 }, /* Crossing enable */
	{ 0x233, 0x02, 12, 2 }, /* Crossing direction */
	{ 0x24b, 0xf0, 13, 16 }, /* Crossing adjustment */
	{ 0x230, 0x30, 14, 4 }, /* Bias DAC */
	{ 0x230, 0x0f, 15, 16 }, /* Modulation DAC */
};

static const struct hg1_seq_field hg1_seq_rx_front[] = {
	{ 0x22a, 0x08, 49, 2 }, /* Output polarity */
	{ 0x22a, 0x07, 3, 8 },  /* LDO */
	{ 0x229, 0xc0, 50, 4 }, /* Output swing */
	{ 0x229, 0x08, 51, 2 }, /* Offset cancellation */
	{ 0x27b, 0x04, 90, 2 }, /* Sleep PD VCM */
};

static const struct hg1_seq_field hg1_seq_rx_clock[] = {
	{ 0x224, 0x02, 71, 2 }, /* LOS reset */
	{ 0x224, 0x01, 72, 2 }, /* LOS clock mode */
};

static const struct hg1_seq_field hg1_seq_rx_threshold[] = {
	{ 0x226, 0x07, 62, 8 },  /* LOS hysteresis */
	{ 0x226, 0x08, 64, 2 },  /* LOS range */
	{ 0x226, 0x20, 65, 2 },  /* LOS input */
	{ 0x227, 0x7f, 61, 128 }, /* LOS reference DAC */
	{ 0x228, 0xc0, 68, 4 },  /* Chopper frequency */
	{ 0x228, 0x30, 63, 4 },  /* LOS sampling */
};

static const struct hg1_seq_field hg1_seq_rx_main[] = {
	{ 0x229, 0x01, 67, 2 }, /* Chopper enable */
	{ 0x229, 0x04, 69, 2 }, /* Magnitude compensation */
	{ 0x229, 0x02, 70, 2 }, /* Buffer autozero */
	{ 0x231, 0x02, 73, 2 }, /* LOS test mode */
	{ 0x231, 0x01, 74, 2 }, /* LOS assertion */
	{ 0x257, 0xc0, 66, 4 }, /* LOS debounce */
	{ 0x27b, 0x01, 84, 2 }, /* Debounce option */
};

static bool hg1_seq_fields_valid(const struct hg1_seq_field *fields,
				unsigned int count, const u8 *parameters)
{
	unsigned int i;

	for (i = 0; i < count; i++)
		if (parameters[fields[i].parameter] >= fields[i].limit)
			return false;
	return true;
}

static const struct hg1_seq_field hg1_seq_apc_front[] = {
	{ 0x23e, 0x01, 53, 2 },  /* TXSD mode */
	{ 0x24c, 0xe0, 54, 8 },  /* TXSD threshold */
	{ 0x244, 0xc0, 39, 4 },  /* Power level ER limit */
	{ 0x23a, 0xff, 26, 256 }, /* Average current */
};

static const struct hg1_seq_field hg1_seq_apc_timers[] = {
	{ 0x23b, 0x0c, 93, 4 },
	{ 0x23b, 0x03, 94, 4 },
};

static const struct hg1_seq_field hg1_seq_apc_txsd[] = {
	{ 0x24c, 0x10, 55, 2 }, /* TIA gain */
	{ 0x24c, 0x08, 56, 2 }, /* High loop gain */
	{ 0x24c, 0x04, 57, 2 }, /* Low loop gain */
	{ 0x24c, 0x03, 58, 4 }, /* On reset count */
	{ 0x27c, 0x03, 59, 4 }, /* Off reset count */
};

static const struct hg1_seq_field hg1_seq_apc_gain[] = {
	{ 0x23d, 0x03, 19, 4 }, /* Settle count */
	{ 0x239, 0x38, 31, 8 }, /* APC loop gain */
	{ 0x239, 0x07, 32, 8 }, /* ERC loop gain */
};

static const struct hg1_seq_field hg1_seq_fsu_fields[] = {
	{ 0x241, 0x40, 41, 2 }, /* Mode */
	{ 0x241, 0x30, 42, 4 }, /* APC loop gain */
	{ 0x241, 0x0c, 43, 4 }, /* APC bias ramp */
	{ 0x241, 0x03, 44, 4 }, /* APC modulation ramp */
	{ 0x242, 0x80, 45, 2 }, /* Reset count */
	{ 0x242, 0x60, 46, 4 }, /* Settle count */
	{ 0x242, 0x18, 47, 4 }, /* ERC loop gain */
	{ 0x242, 0x06, 48, 4 }, /* ERC modulation ramp */
};

static const struct hg1_seq_field hg1_seq_apc_limit_enable[] = {
	{ 0x246, 0x20, 95, 2 },
	{ 0x246, 0x10, 96, 2 },
	{ 0x246, 0x08, 97, 2 },
};

int hg1_seq_startup_validate(const u8 *data, size_t size, unsigned int mode)
{
	const u8 *p;

	/* Accept both the complete 1566-byte default and longer unit files. */
	if (!data || size < RTL8290B_FILE_MIN_SIZE || mode > 2 || data[512] != 133)
		return -EINVAL;
	p = data + RTL8290B_ANALOG_OFFSET;
	if (!hg1_seq_fields_valid(hg1_seq_tx_front, ARRAY_SIZE(hg1_seq_tx_front), p) ||
	    !hg1_seq_fields_valid(hg1_seq_tx_main, ARRAY_SIZE(hg1_seq_tx_main), p) ||
	    !hg1_seq_fields_valid(hg1_seq_rx_front, ARRAY_SIZE(hg1_seq_rx_front), p) ||
	    !hg1_seq_fields_valid(hg1_seq_rx_clock, ARRAY_SIZE(hg1_seq_rx_clock), p) ||
	    !hg1_seq_fields_valid(hg1_seq_rx_threshold, ARRAY_SIZE(hg1_seq_rx_threshold), p) ||
	    !hg1_seq_fields_valid(hg1_seq_rx_main, ARRAY_SIZE(hg1_seq_rx_main), p) ||
	    p[0] > 1 || p[52] > 1 || p[60] > 3 || p[75] > 1 || p[76] > 1 ||
	    p[77] > 1 || p[78] > 1 || p[85] > 3 || p[102] > 4)
		return -EINVAL;
	if (!hg1_seq_fields_valid(hg1_seq_apc_front, ARRAY_SIZE(hg1_seq_apc_front), p) ||
	    !hg1_seq_fields_valid(hg1_seq_apc_timers, ARRAY_SIZE(hg1_seq_apc_timers), p) ||
	    !hg1_seq_fields_valid(hg1_seq_apc_txsd, ARRAY_SIZE(hg1_seq_apc_txsd), p) ||
	    !hg1_seq_fields_valid(hg1_seq_apc_gain, ARRAY_SIZE(hg1_seq_apc_gain), p) ||
	    !hg1_seq_fields_valid(hg1_seq_fsu_fields, ARRAY_SIZE(hg1_seq_fsu_fields), p) ||
	    !hg1_seq_fields_valid(hg1_seq_apc_limit_enable,
				 ARRAY_SIZE(hg1_seq_apc_limit_enable), p) ||
	    p[24] > 3 || p[25] > 1 || p[33] > 1 || p[40] > 1)
		return -EINVAL;
	if (p[53] && p[18] > 7)
		return -EINVAL;
	/* Explicit 12-bit codes are unused when the temperature LUT is selected. */
	if (p[101] != 1 && (p[20] > 15 || p[22] > 15))
		return -EINVAL;
	if (mode == 2) {
		if (p[128] > 15 || p[129] > 31 || p[130] > 7 ||
		    p[131] > 3 || p[133] > 1)
			return -EINVAL;
	} else if (p[27] > 15 || p[28] > 31 || p[29] > 7 || p[34] > 1 ||
		   (!mode && p[30] > 3)) {
		return -EINVAL;
	}
	return 0;
}

static int hg1_seq_startup_check(struct hg1_seq_startup *start,
				const u8 *data, size_t size)
{
	if (!start || !start->map)
		return -EINVAL;
	if (start->error)
		return start->error;
	return hg1_seq_startup_validate(data, size, start->mode);
}

static int hg1_seq_startup_write(struct hg1_seq_startup *start,
				unsigned int reg, unsigned int value)
{
	if (!start->error)
		start->error = hg1_map_write(start->map, reg, value);
	return start->error;
}

static int hg1_seq_startup_bits(struct hg1_seq_startup *start,
			       unsigned int reg, unsigned int mask, unsigned int value)
{
	/* Force each write, even if unchanged: preserve the stock latch sequence. */
	if (!start->error)
		start->error = hg1_map_write_bits(start->map, reg, mask, value);
	return start->error;
}

static void hg1_seq_startup_read(struct hg1_seq_startup *start, unsigned int reg)
{
	unsigned int value;

	/* Preserve the two stock diagnostic reads; their side effects are unknown. */
	if (!start->error)
		start->error = hg1_map_read(start->map, reg, &value);
}

static void hg1_seq_fields_apply(struct hg1_seq_startup *start,
				 const struct hg1_seq_field *fields,
				 unsigned int count, const u8 *parameters)
{
	unsigned int i;

	for (i = 0; i < count && !start->error; i++)
		hg1_seq_startup_bits(start, fields[i].reg, fields[i].mask,
				     parameters[fields[i].parameter] << __ffs(fields[i].mask));
}

int hg1_seq_parameters_load(struct hg1_seq_startup *start, const u8 *data, size_t size)
{
	unsigned int i;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	for (i = 0; i < 256; i++) {
		ret = hg1_seq_startup_write(start, i, data[i]);
		if (ret)
			return ret;
	}
	for (i = 0; i < 128; i++) {
		ret = hg1_seq_startup_write(start, 0x100 + i, data[0x100 + i]);
		if (ret)
			return ret;
	}
	/* The count is metadata, not the first A4 register value. No indirect I/O. */
	for (i = 0; i < data[0x200]; i++) {
		ret = hg1_seq_startup_write(start, 0x200 + i, data[0x201 + i]);
		if (ret)
			return ret;
	}
	return 0;
}

static void hg1_seq_booster(struct hg1_seq_startup *start, bool external)
{
	if (!external) {
		hg1_seq_startup_write(start, 0x204, 0x9e);
		hg1_seq_startup_write(start, 0x205, 0x32);
		hg1_seq_startup_write(start, 0x202, 0xe1);
		hg1_seq_startup_write(start, 0x203, 0xe2);
		hg1_seq_startup_write(start, 0x20d, 0x04);
	} else {
		hg1_seq_startup_write(start, 0x204, 0x8e);
	}
}

static void hg1_seq_tx_init(struct hg1_seq_startup *start, const u8 *p)
{
	hg1_seq_fields_apply(start, hg1_seq_tx_front, ARRAY_SIZE(hg1_seq_tx_front), p);
	hg1_seq_startup_write(start, 0x254, 0x0f);
	hg1_seq_fields_apply(start, hg1_seq_tx_main, ARRAY_SIZE(hg1_seq_tx_main), p);
	hg1_seq_startup_bits(start, 0x230, 0x40, 0);
	hg1_seq_booster(start, p[0]);
	hg1_seq_startup_write(start, 0x222, 1);
	hg1_seq_startup_write(start, 0x212, 2);
}

static void hg1_seq_dac(struct hg1_seq_startup *start, bool external)
{
	if (!external)
		hg1_seq_startup_write(start, 0x223, 0x08);
	hg1_seq_startup_bits(start, 0x224, 0xfc, external ? 0xb8 : 0xbc);
}

static void hg1_seq_rx_init(struct hg1_seq_startup *start, const u8 *p)
{
	hg1_seq_startup_bits(start, 0x229, 0x30, 0x20);
	hg1_seq_fields_apply(start, hg1_seq_rx_front, ARRAY_SIZE(hg1_seq_rx_front), p);
	hg1_seq_startup_bits(start, 0x22b, 0x80, 0);
	hg1_seq_fields_apply(start, hg1_seq_rx_clock, ARRAY_SIZE(hg1_seq_rx_clock), p);
	hg1_seq_startup_read(start, 0x224);
	hg1_seq_startup_bits(start, 0x226, 0xc0, 0xc0);
	hg1_seq_fields_apply(start, hg1_seq_rx_threshold, ARRAY_SIZE(hg1_seq_rx_threshold), p);
	hg1_seq_startup_read(start, 0x228);
	hg1_seq_fields_apply(start, hg1_seq_rx_main, ARRAY_SIZE(hg1_seq_rx_main), p);
	/* Stock treats all nonzero squelch settings (1..3) as true. */
	hg1_seq_startup_bits(start, 0x27b, 0x02, p[85] ? 0x02 : 0);
	hg1_seq_startup_bits(start, 0x27b, 0x08, 0x08);
	hg1_seq_startup_bits(start, 0x25e, 0x01, p[75]);
	/*
	 * Stock uses mask 0x380, then its direct setter explicitly masks the
	 * write to one byte. Preserve that encoding: 0/2/4 clear, 1/3 set.
	 * This does not assign a physical duration or repair the stock mask.
	 */
	hg1_seq_startup_bits(start, 0x256, 0x80, (p[102] & 1) << 7);
	/* These two pin-enable controls are inverted in the chip register. */
	hg1_seq_startup_bits(start, 0x254, 0x80, p[78] ? 0 : 0x80);
	hg1_seq_startup_bits(start, 0x3c1, 0x80, 0x80);
	hg1_seq_startup_bits(start, 0x3c1, 0x20, p[60] == 3 ? 0 : 0x20);
	hg1_seq_startup_bits(start, 0x254, 0x03, p[60]);
	hg1_seq_startup_bits(start, 0x254, 0x40, p[76] << 6);
	hg1_seq_startup_bits(start, 0x281, 0x01, 0x01);
	hg1_seq_startup_bits(start, 0x257, 0x01, p[52]);
	hg1_seq_startup_bits(start, 0x27b, 0x10, p[77] ? 0 : 0x10);
	hg1_seq_dac(start, p[0]);
	hg1_seq_startup_write(start, 0x264, 0x43);
}

int hg1_seq_tx_rx_init(struct hg1_seq_startup *start, const u8 *data, size_t size)
{
	const u8 *p;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	p = data + RTL8290B_ANALOG_OFFSET;
	hg1_seq_tx_init(start, p);
	if (!start->error)
		hg1_seq_rx_init(start, p);
	return start->error;
}

static int hg1_seq_read_value(struct hg1_seq_startup *start,
			      unsigned int reg, unsigned int *value)
{
	if (!start->error)
		start->error = hg1_map_read(start->map, reg, value);
	return start->error;
}

/* Return ESTALE only from a completed, interruptible diagnostic unit. The
 * owner discards the whole sample and waits for its ordinary polling period.
 * Some empty ADC readings leave the sample latch asserted in the stock path.
 * Before releasing the owner, clear it and verify both converter controls.
 * Any transport or restoration error stays sticky and reaches fail-stop. */
static int hg1_ddmi_checkpoint(struct hg1_seq_startup *start,
			       enum hg1_ddmi_unit next)
{
#if defined(__KERNEL__) || defined(HG1_TEST_DDMI_GUARD)
	struct hg1_ddmi_guard *guard = start->ddmi_guard;
	unsigned int latch, reference;

	if (!guard)
		return 0;
	if (start->error)
		return start->error;
	if (guard->late()) {
		if (guard->unit == HG1_DDMI_ADC) {
			if (hg1_seq_startup_bits(start, 0x212, 0x08, 0) ||
			    hg1_seq_read_value(start, 0x212, &latch) ||
			    hg1_seq_read_value(start, 0x24a, &reference))
				return start->error;
			if ((latch & 0x08) || !(reference & 0x02)) {
				start->error = -EIO;
				return start->error;
			}
		}
		guard->unit = HG1_DDMI_STRICT;
		return -ESTALE;
	}
	guard->unit = next;
#else
	(void)start;
	(void)next;
#endif
	return 0;
}

static void hg1_seq_settle(struct hg1_seq_startup *start)
{
	if (!start->error)
		hg1_delay(start, 10000, 11000);
}

static int hg1_seq_scan(struct hg1_seq_startup *start, const u8 *select,
			unsigned int count, unsigned int *previous, unsigned int *last)
{
	unsigned int i;

	for (i = 0; i < count; i++) {
		hg1_seq_startup_write(start, 0x24d, select[i]);
		hg1_seq_settle(start);
		*previous = *last;
		if (hg1_seq_read_value(start, 0x31d, last))
			return start->error;
	}
	return 0;
}

static int hg1_seq_temperature_index(struct hg1_seq_startup *start, unsigned int *index)
{
	unsigned int high, low, value, sum = 0;
	u16 samples[14];
	unsigned int i, j;

	for (i = 0; i < ARRAY_SIZE(samples); i++) {
		if (hg1_seq_read_value(start, 0x302, &high) ||
		    hg1_seq_read_value(start, 0x303, &low))
			return start->error;
		value = clamp_val((high << 1) | (low >> 7), 233, 383);
		/* Sort this bounded sample set without additional bus access. */
		for (j = i; j > 0 && samples[j - 1] > value; j--)
			samples[j] = samples[j - 1];
		samples[j] = value;
	}
	for (i = 2; i < 12; i++)
		sum += samples[i];
	*index = sum / 10 - 233;
	return 0;
}

static int hg1_seq_read_u24(struct hg1_seq_startup *start, unsigned int reg, u32 *value)
{
	unsigned int high, middle, low;

	if (hg1_seq_read_value(start, reg, &high) ||
	    hg1_seq_read_value(start, reg + 1, &middle) ||
	    hg1_seq_read_value(start, reg + 2, &low))
		return start->error;
	*value = (high << 16) | (middle << 8) | low;
	return 0;
}

static int hg1_seq_read_adc(struct hg1_seq_startup *start, unsigned int reg, u32 *value)
{
	if (hg1_seq_read_u24(start, reg, value))
		return start->error;
	*value >>= 2;
	return 0;
}

static int hg1_seq_vmpd_sample(struct hg1_seq_startup *start, u32 *value)
{
	u32 adc, signal, offset, denominator;

	hg1_seq_startup_bits(start, 0x24a, 0x02, 0);
	if (hg1_seq_startup_write(start, 0x212, 0x62))
		return start->error;
	/* Stock sets TASK_UNINTERRUPTIBLE and schedules a one-tick timeout. */
	hg1_delay(start, 10000, 10000);
	hg1_seq_startup_bits(start, 0x212, 0x08, 0x08);
	if (hg1_seq_read_adc(start, 0x30e, &adc))
		return start->error;
	hg1_seq_startup_bits(start, 0x24a, 0x02, 0x02);
	if (hg1_seq_read_adc(start, 0x30b, &signal))
		return start->error;
	if (!signal) {
		/* Stock stores zero before returning its invalid-sample status.
		 * The caller includes that zero in its fixed 20-sample average. */
		*value = 0;
		return 0;
	}
	if (hg1_seq_read_adc(start, 0x314, &offset))
		return start->error;
	denominator = adc - offset;
	if (!denominator) {
		start->error = -ERANGE;
		return start->error;
	}
	/* Preserve stock unsigned subtraction and low-word quotient truncation. */
	*value = (u32)div_u64((u64)(u32)(signal - offset) * 1200, denominator);
	return hg1_seq_startup_bits(start, 0x212, 0x08, 0);
}

int hg1_seq_vmpd_calibrate(struct hg1_seq_startup *start, const u8 *data, size_t size)
{
	unsigned int saved, i;
	u32 sample = 0, sum = 0;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!start->apc_configured)
		return -EINVAL;
	if (start->vmpd_calibrated)
		return -EALREADY;
	if (hg1_seq_read_value(start, 0x230, &saved))
		return start->error;
	hg1_seq_startup_write(start, 0x230, 0x80);
	hg1_seq_startup_bits(start, 0x24b, 0x0c, 0x0c);
	for (i = 0; i < 20; i++) {
		if (hg1_seq_vmpd_sample(start, &sample))
			return start->error;
		sum += sample;
	}
	hg1_seq_startup_bits(start, 0x24b, 0x0c, 0x08);
	hg1_seq_startup_write(start, 0x230, saved);
	hg1_seq_startup_bits(start, 0x24a, 0x02, 0x02);
	if (start->error)
		return start->error;
	/* A completely empty (or truncated-to-zero) aggregate is unusable.
	 * Restore the saved DAC bracket before rejecting it. */
	if (!(sum / 20)) {
		start->error = -ENODATA;
		return start->error;
	}
	start->vmpd_value = sum / 20;
	start->vmpd_calibrated = true;
	return 0;
}

static int hg1_seq_apd_lut(struct hg1_seq_startup *start, const u8 *lut)
{
	unsigned int index;

	if (hg1_seq_temperature_index(start, &index))
		return start->error;
	return hg1_seq_startup_bits(start, 0x264, 0xff, lut[index]);
}

int hg1_seq_apd_init(struct hg1_seq_startup *start, const u8 *data, size_t size)
{
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (start->apd_configured)
		return -EALREADY;
	if (!data[RTL8290B_ANALOG_OFFSET] && hg1_seq_apd_lut(start, data + 768))
		return start->error;
	start->apd_configured = true;
	return 0;
}

static void hg1_seq_laser_code(struct hg1_seq_startup *start, bool modulation,
			       unsigned int code)
{
	hg1_seq_startup_bits(start, 0x23d, 0x80, 0);
	hg1_seq_startup_bits(start, modulation ? 0x237 : 0x236, 0xff, code >> 4);
	hg1_seq_startup_bits(start, 0x238, modulation ? 0xf0 : 0x0f,
			     (code & 0x0f) << (modulation ? 4 : 0));
	hg1_seq_startup_bits(start, 0x23d, 0x80, 0x80);
}

static int hg1_seq_laser_lut(struct hg1_seq_startup *start, const u8 *lut, u8 mode)
{
	unsigned int index;

	/* Even stock loop mode 1, which writes no code, takes the temperature. */
	if (hg1_seq_temperature_index(start, &index))
		return start->error;
	if (!mode || mode == 3)
		hg1_seq_laser_code(start, false, lut[2 * index] << 4);
	if (!mode || mode == 2)
		hg1_seq_laser_code(start, true, lut[2 * index + 1] << 4);
	return start->error;
}

static void hg1_seq_apc_limit(struct hg1_seq_startup *start, unsigned int bit,
			      unsigned int reg, unsigned int value)
{
	hg1_seq_startup_bits(start, 0x246, BIT(bit), 0);
	hg1_seq_startup_bits(start, reg, 0xff, value);
	hg1_seq_startup_bits(start, 0x246, BIT(bit), BIT(bit));
}

int hg1_seq_apc_init(struct hg1_seq_startup *start, const u8 *data, size_t size)
{
	static const u8 first_scan[] = { 0xa8, 0xb0, 0xd0, 0xd8, 0xe8, 0xe0 };
	static const u8 second_scan[] = { 0xb0, 0xd0, 0xb8, 0xb0, 0xd0, 0xc0 };
	static const u8 loop_mode[] = { 0, 3, 1, 2 };
	unsigned int value, previous = 0, last = 0, option;
	const u8 *p;
	bool mode2, pending;
	int offset, ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (start->apc_configured)
		return -EALREADY;
	p = data + RTL8290B_ANALOG_OFFSET;
	mode2 = start->mode == 2;
	pending = p[40] && !p[107];
	hg1_seq_startup_write(start, 0x380, 1);
	if (hg1_seq_read_value(start, 0x380, &value))
		return start->error;
	if (value != 1) {
		start->error = -EIO;
		return start->error;
	}
	hg1_seq_settle(start);
	hg1_seq_startup_bits(start, 0x24e, 0x80, 0x80);
	hg1_seq_startup_write(start, 0x23e, 0xfd);
	hg1_seq_startup_write(start, 0x23f, 0xfd);
	hg1_seq_fields_apply(start, hg1_seq_apc_front, ARRAY_SIZE(hg1_seq_apc_front), p);
	hg1_seq_startup_bits(start, 0x23b, 0xf0, p[mode2 ? 128 : 27] << 4);
	hg1_seq_fields_apply(start, hg1_seq_apc_timers, ARRAY_SIZE(hg1_seq_apc_timers), p);
	value = start->mode == 1 ? 0 : p[mode2 ? 131 : 30];
	hg1_seq_startup_bits(start, 0x240, 0x03, value);
	hg1_seq_fields_apply(start, hg1_seq_apc_txsd, ARRAY_SIZE(hg1_seq_apc_txsd), p);
	if (hg1_seq_scan(start, first_scan, ARRAY_SIZE(first_scan), &previous, &last))
		return start->error;
	hg1_seq_startup_bits(start, 0x243, 0x80, 0x80);
	hg1_seq_startup_bits(start, 0x284, 0x40, p[33] << 6);
	hg1_seq_startup_bits(start, 0x284, 0x20, p[33] << 5);
	hg1_seq_startup_bits(start, 0x284, 0x10, p[33] << 4);
	if (hg1_seq_read_value(start, 0x27c, &value))
		return start->error;
	/* Both pulse edges use the same original read, as in the stock sequence. */
	hg1_seq_startup_write(start, 0x27c, value & 0xf7);
	hg1_seq_startup_write(start, 0x27c, value | 0x08);
	if (hg1_seq_scan(start, second_scan, ARRAY_SIZE(second_scan), &previous, &last))
		return start->error;
	option = p[mode2 ? 139 : 114];
	if (option >= 1 && option <= 3) {
		/* Stock takes the sign from the preceding sample, not last's bit 7. */
		offset = last & 0x7f;
		if (!(previous & 1))
			offset = -offset;
		offset = max(offset - 15 * (int)option, -127);
		value = abs(offset) | (offset > 0 ? 0x80 : 0);
		hg1_seq_startup_write(start, 0x243, 0x82);
		hg1_seq_startup_write(start, 0x245, value);
		hg1_seq_startup_write(start, 0x243, 0xa2);
	}
	if (p[101] == 1) {
		if (hg1_seq_laser_lut(start, data + 1024, p[24]))
			return start->error;
	} else {
		hg1_seq_laser_code(start, false, (p[20] << 8) | p[21]);
		hg1_seq_laser_code(start, true, (p[22] << 8) | p[23]);
	}
	hg1_seq_startup_bits(start, 0x27c, 0xc0, loop_mode[p[24]] << 6);
	/* Valid extension inputs 0 and 1 both clear this bit in the stock driver. */
	hg1_seq_startup_bits(start, 0x24a, 0x10, 0);
	hg1_seq_startup_bits(start, 0x23d, 0x70, (p[53] ? p[18] : 2) << 4);
	hg1_seq_fields_apply(start, hg1_seq_apc_gain, ARRAY_SIZE(hg1_seq_apc_gain), p);
	hg1_seq_startup_bits(start, 0x23c, 0xf8, p[mode2 ? 129 : 28] << 3);
	hg1_seq_startup_bits(start, 0x23c, 0x07, p[mode2 ? 130 : 29]);
	hg1_seq_fields_apply(start, hg1_seq_fsu_fields, ARRAY_SIZE(hg1_seq_fsu_fields), p);
	if (pending) {
		hg1_seq_startup_bits(start, 0x27c, 0x20, 0);
		hg1_seq_startup_bits(start, 0x27c, 0x10, 0x10);
		hg1_seq_startup_bits(start, 0x20e, 0x80, 0x80);
	}
	hg1_seq_startup_bits(start, 0x27c, 0x20, p[40] << 5);
	hg1_seq_apc_limit(start, 2, 0x247, p[36]);
	hg1_seq_apc_limit(start, 1, 0x248, p[37]);
	hg1_seq_apc_limit(start, 0, 0x249, p[38]);
	hg1_seq_fields_apply(start, hg1_seq_apc_limit_enable,
			     ARRAY_SIZE(hg1_seq_apc_limit_enable), p);
	hg1_seq_startup_bits(start, 0x283, 0xff, p[mode2 ? 134 : 35]);
	hg1_seq_startup_bits(start, 0x284, 0x80, p[mode2 ? 133 : 34] << 7);
	if (hg1_seq_read_value(start, 0x31f, &value))
		return start->error;
	hg1_seq_startup_bits(start, 0x232, 0xc0, (value & 3) << 6);
	if (!start->error) {
		start->apc_configured = true;
		start->fsu_pending = pending;
	}
	return start->error;
}

static u32 hg1_seq_file_word(const u8 *p)
{
	return ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static int hg1_seq_current_read(struct hg1_seq_startup *start, bool modulation,
				 unsigned int *reading)
{
	unsigned int high, low, code;

	if (hg1_seq_read_value(start, modulation ? 0x320 : 0x321, &high) ||
	    hg1_seq_read_value(start, 0x322, &low))
		return start->error;
	code = (high << 4) | (modulation ? low >> 4 : low & 0x0f);
	*reading = (code * 100000 >> 13) << 1;
	return 0;
}

static int hg1_seq_fsu_adjust(struct hg1_seq_startup *start, const u8 *data,
			       bool *adjusted)
{
	unsigned int loop, modulation, bias, temperature, reference, mod_code, bias_code;
	u32 target, step;
	u64 adjusted_target;
	int next_bias;

	if (hg1_seq_read_value(start, 0x27c, &loop) ||
	    hg1_seq_current_read(start, true, &modulation) ||
	    hg1_seq_current_read(start, false, &bias) ||
	    hg1_seq_temperature_index(start, &temperature))
		return start->error;
	temperature += 233;
	/* Mode 1 shares this target with mode 2, unlike the APC field selection. */
	target = hg1_seq_file_word(data + (start->mode ? 1554 : 1546));
	if (!target)
		target = 50000;
	reference = (data[1558] << 8) | data[1559];
	if (!reference)
		reference = 333;
	/* Keep stock rounding for valid inputs, but do not wrap a corrupted
	 * thermal target into an apparently valid DAC request. The pure planner
	 * uses the same rejection; create() already bounds target * 18. */
	step = target * 18 / 300;
	if (temperature >= reference) {
		adjusted_target = (u64)target + (u64)(temperature - reference) * step;
		if (adjusted_target > UINT32_MAX) {
			start->error = -ERANGE;
			return start->error;
		}
		target = min((u32)adjusted_target, 80000U);
	}
	if (modulation >= (target << 3) / 10)
		return 0;
	next_bias = max((int)bias - (int)((target - modulation) >> 1), 4000);
	modulation = target >> 1;
	bias = next_bias >> 1;
	/* Stock silently ignores an out-of-range setter result; fail this attempt. */
	if (modulation > 50000 || bias > 50000) {
		start->error = -ERANGE;
		return start->error;
	}
	mod_code = modulation == 50000 ? 4095 : (modulation << 13) / 100000;
	bias_code = (bias << 13) / 100000;
	hg1_seq_startup_bits(start, 0x27c, 0xc0, 0);
	/* Load both codes under one latch, modulation first, then restore the loop. */
	hg1_seq_startup_bits(start, 0x23d, 0x80, 0);
	hg1_seq_startup_bits(start, 0x237, 0xff, mod_code >> 4);
	hg1_seq_startup_bits(start, 0x238, 0xf0, (mod_code & 0x0f) << 4);
	hg1_seq_startup_bits(start, 0x236, 0xff, bias_code >> 4);
	hg1_seq_startup_bits(start, 0x238, 0x0f, bias_code & 0x0f);
	hg1_seq_startup_bits(start, 0x23d, 0x80, 0x80);
	hg1_seq_startup_bits(start, 0x27c, 0xc0, loop & 0xc0);
	if (!start->error)
		*adjusted = true;
	return start->error;
}

int hg1_seq_bandwidth_service(struct hg1_seq_startup *start,
			      const u8 *data, size_t size,
			      const struct hg1_seq_bandwidth_source *source,
			      struct hg1_seq_bandwidth_result *result)
{
	struct hg1_seq_bandwidth_result sample = {};
	unsigned int status, header, range, first, last, id, i;
	u32 length = 0, previous_end = 0, previous_id = 0;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!source || !source->read || !source->write || !result ||
	    !start->cold_configured || !start->post_cold_configured)
		return -EINVAL;
	if (!hg1_seq_file_word(data + 1354) ||
	    (data[1560] != 0 && data[1560] != 3) ||
	    source->pon_mode != 1 || source->ploam_state != 5) {
		*result = sample;
		return 0;
	}
	if (source->calibrating)
		return -EBUSY;

	start->error = source->write(source->context, 0x70200c, 0);
	if (!start->error)
		start->error = source->write(source->context, 0x70200c, 0x4020);
	if (!start->error)
		start->error = source->write(source->context, 0x70200c, 0x8020);
	if (start->error)
		return start->error;
	hg1_delay(start, 10000, 11000);
	if (start->error)
		return start->error;
	start->error = source->read(source->context, 0x702010, &status);
	if (start->error)
		return start->error;
	if (status & BIT(8))
		return -EOVERFLOW;
	for (i = 0; i < 32; i++) {
		start->error = source->read(source->context, 0x702400 + 8 * i, &header);
		if (start->error)
			return start->error;
		start->error = source->read(source->context, 0x702404 + 8 * i, &range);
		if (start->error)
			return start->error;
		if (!(header & BIT(23)))
			continue;
		first = range & 0xffff;
		last = range >> 16;
		if (last < first)
			return -ERANGE;
		id = (header >> 24) & 0xf;
		if (sample.valid_entries && id == previous_id && first == previous_end + 1) {
			length += last + 1 - first;
		} else {
			length = last + 1 - first;
			sample.groups++;
		}
		sample.valid_entries++;
		sample.max_group_length = max(sample.max_group_length, length);
		previous_end = last;
		previous_id = id;
	}
	if (!sample.valid_entries)
		return -ENODATA;
	sample.captured = true;
	if (sample.max_group_length < 125) {
		sample.adjustment_requested = true;
		ret = hg1_seq_fsu_adjust(start, data, &sample.adjusted);
		if (ret)
			return ret;
	}
	*result = sample;
	return 0;
}

int hg1_seq_fsu_check(struct hg1_seq_startup *start, const u8 *data, size_t size)
{
	unsigned int status;
	bool adjusted = false;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!start->apc_configured)
		return -EINVAL;
	if (!start->fsu_pending)
		return 0;
	hg1_seq_startup_write(start, 0x24d, 0xb0);
	if (hg1_seq_read_value(start, 0x31d, &status))
		return start->error;
	/* Both stock completion branches imply bits 5:4; other bits are ignored. */
	if ((status & 0x30) != 0x30)
		return -EAGAIN;
	hg1_seq_startup_bits(start, 0x20e, 0x80, 0);
	hg1_seq_startup_bits(start, 0x27c, 0x10, 0);
	if (start->error)
		return start->error;
	if ((data[1560] == 0 || data[1560] == 2) && hg1_seq_file_word(data + 1354)) {
		if (hg1_seq_fsu_adjust(start, data, &adjusted))
			return start->error;
	}
	start->fsu_adjusted = adjusted;
	start->fsu_pending = false;
	return 0;
}

static int hg1_seq_startup_poll(struct hg1_seq_startup *start, unsigned reg,
 unsigned mask, unsigned expected, u32 budget)
{
 u64 first, now, previous; unsigned value, polls=0;
 if(start->error) return start->error;
 first=previous=start->map->bus.time_us(start->map->bus.context);
 for(;;) {
  if(hg1_seq_read_value(start,reg,&value)) return start->error;
  if((value&mask)==expected) return 0;
  now=start->map->bus.time_us(start->map->bus.context);
  if(now<previous || ++polls>20000) return start->error=-EPROTO;
  if(now-first>=budget) return start->error=-ETIMEDOUT;
  previous=now;
  hg1_delay(start,251,1000);
  if(start->error) return start->error;
 }
}

static int hg1_seq_startup_fault_read(struct hg1_seq_startup *start, u8 action,
				      struct hg1_seq_startup_fault *fault)
{
	unsigned int value, high, low;

	if (hg1_seq_read_value(start, 0x389, &value))
		return start->error;
	fault->initial = value;
	if (!value)
		return 0;
	/* Preserve the diagnostic helper's second status read and conditional ADC. */
	if (hg1_seq_read_value(start, 0x389, &value))
		return start->error;
	fault->status = value;
	if (hg1_seq_read_value(start, 0x38a, &value))
		return start->error;
	fault->extra = value;
	if (fault->status & 1) {
		if (hg1_seq_read_value(start, 0x31e, &high) ||
		    hg1_seq_read_value(start, 0x31f, &low))
			return start->error;
		fault->code = (high << 8) | low;
		fault->code_valid = true;
	}
	if (hg1_seq_read_value(start, 0x383, &value))
		return start->error;
	fault->init_status = value;
	if ((value & 0x10) && action) {
		hg1_seq_startup_bits(start, 0x254, 0x04, 0);
		hg1_seq_startup_bits(start, 0x254, 0x08, 0);
		if (hg1_seq_startup_bits(start, 0x204, 0x10, 0))
			return start->error;
		fault->action_applied = true;
	}
	return 0;
}

int hg1_seq_cold_init(struct hg1_seq_startup *start, const u8 *data, size_t size,
		       const struct hg1_seq_startup_timeouts *timeouts)
{
	struct hg1_seq_startup_fault fault = {};
	struct hg1_seq_startup_timeouts budget;
	unsigned int high, low, variant, code;
	const u8 *p;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!timeouts)
		return -EINVAL;
	budget = *timeouts;
	if (!budget.power_on || !budget.rcal || !budget.ready)
		return -EINVAL;
	p = data + RTL8290B_ANALOG_OFFSET;
	/* Check even conditional fault-action inputs before the first bus access. */
	if (p[1] > 7 || p[2] > 7 || p[98] > 3 || p[99] > 1 ||
	    p[79] > 1 || p[80] > 15 || p[82] > 15)
		return -EINVAL;
	if (start->cold_started || start->cold_configured || start->fault_sampled ||
	    start->apc_configured || start->vmpd_calibrated || start->apd_configured ||
	    start->txsd_fsu_seen || start->ddmi_thresholds_configured ||
	    start->post_cold_configured || start->ddmi_phase ||
	    start->fsu_pending || start->fsu_adjusted)
		return -EALREADY;
	start->cold_started = true;
	if (hg1_seq_read_value(start, 0x390, &high) ||
	    hg1_seq_read_value(start, 0x391, &low))
		return start->error;
	if (high != 0x82 || low != 0x90) {
		start->error = -ENODEV;
		return start->error;
	}
	/* Repeat the core's full-byte variant check before any destructive reset. */
	if (hg1_seq_read_value(start, 0x394, &variant))
		return start->error;
	if (variant != 1) {
		start->error = -ENODEV;
		return start->error;
	}
	if (hg1_seq_startup_bits(start, 0x399, 0x01, 0x01))
		return start->error;
	hg1_delay(start, 20000, 21000);
	if (start->error)
		return start->error;
	if (start->check_power_after_reset) {
		ret = start->check_power_after_reset(start->map->bus.context);
		if (ret)
			return start->error = ret < 0 ? ret : -EIO;
	}
	if (hg1_seq_parameters_load(start, data, size))
		return start->error;
	hg1_seq_startup_bits(start, 0x27b, 0x10, 0x10);
	hg1_seq_startup_write(start, 0x230, 0x40);
	hg1_seq_startup_write(start, 0x231, 0xa0);
	hg1_seq_startup_bits(start, 0x228, 0x07, p[1]);
	hg1_seq_startup_bits(start, 0x22e, 0xe0, p[2] << 5);
	hg1_seq_startup_bits(start, 0x222, 0x01, 0x01);
	hg1_seq_startup_bits(start, 0x256, 0x30, p[98] << 4);
	hg1_seq_startup_write(start, 0x259, 0);
	hg1_seq_startup_write(start, 0x25a, 0);
	/* Stock ignores these timeouts; never continue on an unready device. */
	if (hg1_seq_startup_poll(start, 0x383, 0xe0, 0xc0, budget.power_on) ||
	    hg1_seq_startup_poll(start, 0x301, 0x80, 0x80, budget.rcal))
		return start->error;
	hg1_seq_startup_bits(start, 0x3c0, 0x01, 0x01);
	if (hg1_seq_startup_poll(start, 0x382, 0x04, 0x04, budget.ready))
		return start->error;
	if (hg1_seq_apc_init(start, data, size) ||
	    hg1_seq_vmpd_calibrate(start, data, size) ||
	    hg1_seq_tx_rx_init(start, data, size) ||
	    hg1_seq_apd_init(start, data, size))
		return start->error;
	hg1_seq_startup_bits(start, 0x235, 0xff, 0xcf);
	hg1_seq_startup_bits(start, 0x25f, 0xff, 0x02);
	hg1_seq_startup_bits(start, 0x260, 0xff, 0);
	if (hg1_seq_startup_fault_read(start, p[99], &fault))
		return start->error;
	hg1_seq_startup_bits(start, 0x27b, 0x20, p[79] << 5);
	code = (p[80] << 8) | p[81];
	hg1_seq_startup_bits(start, 0x270, 0xff, code >> 4);
	hg1_seq_startup_bits(start, 0x272, 0xf0, (code & 0x0f) << 4);
	code = (p[82] << 8) | p[83];
	hg1_seq_startup_bits(start, 0x271, 0xff, code >> 4);
	hg1_seq_startup_bits(start, 0x272, 0x0f, code & 0x0f);
	if (start->error)
		return start->error;
	start->fault = fault;
	start->fault_sampled = true;
	if (fault.initial) {
		start->error = -EIO;
		return start->error;
	}
	start->cold_configured = true;
	return 0;
}

static int hg1_seq_signed_word(unsigned int value)
{
	return (int)(value & 0x7fff) - (int)(value & 0x8000);
}

int hg1_seq_ddmi_thresholds_init(struct hg1_seq_startup *start,
				 const u8 *data, size_t size)
{
	unsigned int high, low, limit;
	u32 adc, offset, code;
	int temperature, ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!start->cold_configured)
		return -EINVAL;
	if (start->ddmi_thresholds_configured)
		return -EALREADY;
	if (hg1_seq_read_value(start, 0x100, &high) ||
	    hg1_seq_read_value(start, 0x101, &low))
		return start->error;
	/* Signed DIV truncates toward zero, including negative fractions. */
	temperature = hg1_seq_signed_word((high << 8) | low) / 128;
	if (hg1_seq_startup_bits(start, 0x26e, 0xff, (unsigned int)temperature & 0xff) ||
	    hg1_seq_read_value(start, 0x108, &high) ||
	    hg1_seq_read_value(start, 0x109, &low))
		return start->error;
	limit = (high << 8) | low;
	if (hg1_seq_startup_bits(start, 0x212, 0xff, 0x62))
		return start->error;
	hg1_delay(start, 10000, 10000);
	hg1_seq_startup_bits(start, 0x212, 0xff, 0x6a);
	if (hg1_seq_read_u24(start, 0x30e, &adc) ||
	    hg1_seq_read_u24(start, 0x314, &offset) ||
	    hg1_seq_startup_bits(start, 0x212, 0x08, 0))
		return start->error;
	/* Preserve stock unsigned word subtraction and the low quotient word. */
	code = (u32)div_u64((u64)(u32)(limit - 12000) * (u32)(adc - offset), 12000);
	code += adc;
	if (hg1_seq_startup_bits(start, 0x26f, 0xff,
				code < 0x1000000 ? code >> 16 : 0xf0))
		return start->error;
	if (code >= 0x1000000) {
		start->error = -ERANGE;
		return start->error;
	}
	start->ddmi_thresholds_configured = true;
	return 0;
}

static int hg1_seq_user_parameters_apply(struct hg1_seq_startup *start, const u8 *data)
{
	unsigned int i;

	if (data[1385] >= 1 && data[1385] <= 7)
		hg1_seq_startup_write(start, 0x25b, data[1385]);
	if (data[1386])
		hg1_seq_startup_write(start, 0x269, data[1386]);
	if (data[1387])
		hg1_seq_startup_write(start, 0x26a, data[1387]);
	if (hg1_seq_startup_bits(start, 0x268, 0xf0, 0))
		return start->error;
	/* Stock reprograms A0 after loading user parameters, even if unchanged. */
	for (i = 0; i < 256; i++)
		if (hg1_seq_startup_write(start, i, data[i]))
			return start->error;
	return 0;
}

int hg1_seq_post_cold_init(struct hg1_seq_startup *start,
			  const u8 *data, size_t size)
{
	unsigned int rate;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!start->cold_configured)
		return -EINVAL;
	if (start->post_cold_configured || start->ddmi_thresholds_configured)
		return -EALREADY;
	ret = hg1_seq_user_parameters_apply(start, data);
	if (ret)
		return ret;
	ret = hg1_seq_ddmi_thresholds_init(start, data, size);
	if (ret)
		return ret;
	/* Module init computes a rate; the FSU worker divides by that rate again. */
	rate = data[1508] >= 1 && data[1508] <= 100 ? 100 / data[1508] : 100;
	start->fsu_interval_stock_ticks = 100 / rate;
	start->txsd_fsu_seen = false;
	start->post_cold_configured = true;
	return 0;
}

int hg1_seq_irq_service(struct hg1_seq_startup *start, const u8 *data, size_t size,
			bool calibrating, struct hg1_seq_irq_result *result)
{
	static const u8 loop_modes[] = { 0, 2, 3, 1 };
	struct hg1_seq_irq_result sample = {};
	unsigned int status0, status1, mask0, mask1, value;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!result || !start->cold_configured || !start->post_cold_configured)
		return -EINVAL;
	if (hg1_seq_read_value(start, 0x384, &status0) ||
	    hg1_seq_read_value(start, 0x385, &status1))
		return start->error;
	sample.status[0] = status0;
	sample.status[1] = status1;
	if (!status0 && !status1)
		goto publish;
	if (hg1_seq_read_value(start, 0x259, &mask0) ||
	    hg1_seq_read_value(start, 0x25a, &mask1))
		return start->error;
	sample.mask[0] = mask0;
	sample.mask[1] = mask1;
	sample.masks_valid = true;
	hg1_seq_startup_write(start, 0x259, 0xff);
	if (hg1_seq_startup_write(start, 0x25a, 0xff))
		return start->error;
	if (status0 & BIT(5)) {
		if (hg1_seq_read_value(start, 0x386, &value))
			return start->error;
		sample.detail = value;
		sample.detail_valid = true;
	}
	if ((status0 & BIT(0)) && !(mask0 & BIT(0)) && !calibrating) {
		if (hg1_seq_read_value(start, 0x27c, &value) ||
		    hg1_seq_laser_lut(start, data + 1024, loop_modes[value >> 6]))
			return start->error;
		sample.temperature_serviced = true;
		if (!data[RTL8290B_ANALOG_OFFSET]) {
			/* Stock takes a fresh temperature sample for the APD table. */
			if (hg1_seq_apd_lut(start, data + 768))
				return start->error;
			sample.apd_updated = true;
		}
	}
	/* No compensating I/O after an error: the owner must recover the device. */
	hg1_seq_startup_write(start, 0x259, mask0);
	if (hg1_seq_startup_write(start, 0x25a, mask1))
		return start->error;
publish:
	*result = sample;
	return 0;
}

static int hg1_seq_ddmi_temperature(struct hg1_seq_startup *start,
				    const u8 *data, int *value)
{
	unsigned int index, high, low, whole, encoded;
	int bias = (int)(data[1384] & 0x7f) - (int)(data[1384] & 0x80);

	if (hg1_seq_temperature_index(start, &index) ||
	    hg1_seq_read_value(start, 0x303, &high) ||
	    hg1_seq_read_value(start, 0x304, &low))
		return start->error;
	/* Stock takes the fractional bits after its trimmed whole-code average. */
	whole = (u16)((int)index + 233 - bias);
	encoded = ((whole - 273) << 8) | ((high & 0x7f) << 1) | (low >> 7);
	*value = hg1_seq_signed_word(encoded);
	return 0;
}

static int hg1_seq_ddmi_vcc(struct hg1_seq_startup *start, int *value)
{
	u32 adc, offset, supply, denominator, voltage;

	hg1_seq_startup_bits(start, 0x225, 0xff, 0x1e);
	hg1_seq_startup_bits(start, 0x24a, 0x02, 0);
	if (hg1_seq_startup_write(start, 0x212, 0x62))
		return start->error;
	hg1_delay(start, 10000, 10000);
	hg1_seq_startup_bits(start, 0x212, 0x08, 0x08);
	if (hg1_seq_read_u24(start, 0x30e, &adc))
		return start->error;
	hg1_seq_startup_bits(start, 0x24a, 0x02, 0x02);
	if (hg1_seq_read_u24(start, 0x314, &offset) ||
	    hg1_seq_read_u24(start, 0x308, &supply) ||
	    hg1_seq_startup_bits(start, 0x212, 0x08, 0))
		return start->error;
	/* Unlike cold VMPD calibration, VDD uses all 24 ADC bits. */
	denominator = adc - offset;
	if (!denominator) {
		start->error = -ERANGE;
		return start->error;
	}
	voltage = (u32)div_u64((u64)(u32)(supply - adc) * 1200000, denominator);
	voltage += 1200000;
	*value = voltage / 100;
	return 0;
}

static int hg1_seq_ddmi_publish(struct hg1_seq_startup *start,
				enum hg1_seq_ddmi_channel channel, u32 value)
{
	unsigned int reg = 0x160 + 2 * channel, high, low, i, bit;
	unsigned int threshold;
	bool rx = channel == RTL8290B_DDMI_RX_POWER;
	bool crossed;

	hg1_seq_startup_write(start, reg, ((unsigned int)value >> 8) & 0xff);
	hg1_seq_startup_write(start, reg + 1, value & 0xff);
	for (i = 0; i < 4; i++) {
		/* Stock RX shares the TX thresholds, with its own alarm bytes. */
		reg = 0x100 + 8 * (rx ? RTL8290B_DDMI_TX_POWER : channel) + 2 * i;
		if (hg1_seq_read_value(start, reg, &high) ||
		    hg1_seq_read_value(start, reg + 1, &low))
			return start->error;
		threshold = (high << 8) | low;
		if (channel == RTL8290B_DDMI_TEMPERATURE) {
			int sample = hg1_seq_signed_word(value);
			int limit = hg1_seq_signed_word(threshold);

			crossed = i & 1 ? sample < limit : sample > limit;
		} else {
			crossed = i & 1 ? value < threshold : value > threshold;
		}
		if (crossed) {
			/* Alarms are sticky, including an already-set bit's stock RMW. */
			bit = BIT(7 - 2 * (rx ? 0 : channel) - (i & 1));
			reg = (i < 2 ? 0x170 : 0x174) + (rx ? 1 : 0);
			if (hg1_seq_startup_bits(start, reg, bit, bit))
				return start->error;
		}
	}
	return start->error;
}

static int hg1_seq_ddmi_channel_refresh(struct hg1_seq_startup *start, const u8 *data,
					enum hg1_seq_ddmi_channel channel, int *value)
{
	unsigned int bias_current;
	int sample = 0, ret;

#if defined(__KERNEL__) || defined(HG1_TEST_DDMI_GUARD)
	ret = hg1_ddmi_checkpoint(start, channel == RTL8290B_DDMI_VCC ?
				  HG1_DDMI_ADC : HG1_DDMI_PASSIVE);
	if (ret)
		return ret;
#endif
	switch (channel) {
	case RTL8290B_DDMI_TEMPERATURE:
		ret = hg1_seq_ddmi_temperature(start, data, &sample);
		break;
	case RTL8290B_DDMI_VCC:
		ret = hg1_seq_ddmi_vcc(start, &sample);
		break;
	case RTL8290B_DDMI_BIAS:
		ret = hg1_seq_current_read(start, false, &bias_current);
		if (!ret)
			sample = bias_current / 2; /* FSU uses uA; DDMI uses 2-uA units. */
		break;
	default:
		return -EINVAL;
	}
#if defined(__KERNEL__) || defined(HG1_TEST_DDMI_GUARD)
	if (ret)
		return ret;
	ret = hg1_ddmi_checkpoint(start, HG1_DDMI_STRICT);
	if (ret)
		return ret;
	if (hg1_seq_ddmi_publish(start, channel, sample))
#else
	/* The offline factory reader reports the saved transport error. */
	if (ret || hg1_seq_ddmi_publish(start, channel, sample))
#endif
		return start->error;
	*value = sample;
	return 0;
}

int hg1_seq_ddmi_refresh(struct hg1_seq_startup *start, const u8 *data, size_t size,
			 enum hg1_seq_ddmi_channel channel, int *value)
{
	unsigned int gate;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!start->cold_configured || !value ||
	    (unsigned int)channel > RTL8290B_DDMI_BIAS)
		return -EINVAL;
	if (hg1_seq_read_value(start, 0x253, &gate))
		return start->error;
	if (gate & 0x10)
		return -EAGAIN;
	return hg1_seq_ddmi_channel_refresh(start, data, channel, value);
}

/* round(25 * 2^(code / 32)), generated independently with 80-digit arithmetic. */
static const u16 hg1_seq_gain_factor[256] = {
	25, 26, 26, 27, 27, 28, 28, 29,
	30, 30, 31, 32, 32, 33, 34, 35,
	35, 36, 37, 38, 39, 39, 40, 41,
	42, 43, 44, 45, 46, 47, 48, 49,
	50, 51, 52, 53, 55, 56, 57, 58,
	59, 61, 62, 63, 65, 66, 68, 69,
	71, 72, 74, 75, 77, 79, 81, 82,
	84, 86, 88, 90, 92, 94, 96, 98,
	100, 102, 104, 107, 109, 111, 114, 116,
	119, 122, 124, 127, 130, 133, 135, 138,
	141, 145, 148, 151, 154, 158, 161, 165,
	168, 172, 176, 179, 183, 187, 192, 196,
	200, 204, 209, 213, 218, 223, 228, 233,
	238, 243, 248, 254, 259, 265, 271, 277,
	283, 289, 295, 302, 308, 315, 322, 329,
	336, 344, 351, 359, 367, 375, 383, 391,
	400, 409, 418, 427, 436, 446, 456, 465,
	476, 486, 497, 508, 519, 530, 542, 554,
	566, 578, 591, 604, 617, 630, 644, 658,
	673, 687, 703, 718, 734, 750, 766, 783,
	800, 818, 835, 854, 872, 892, 911, 931,
	951, 972, 993, 1015, 1037, 1060, 1083, 1107,
	1131, 1156, 1181, 1207, 1234, 1261, 1288, 1317,
	1345, 1375, 1405, 1436, 1467, 1499, 1532, 1566,
	1600, 1635, 1671, 1707, 1745, 1783, 1822, 1862,
	1903, 1944, 1987, 2030, 2075, 2120, 2167, 2214,
	2263, 2312, 2363, 2415, 2468, 2522, 2577, 2633,
	2691, 2750, 2810, 2872, 2934, 2999, 3064, 3131,
	3200, 3270, 3342, 3415, 3490, 3566, 3644, 3724,
	3805, 3889, 3974, 4061, 4150, 4241, 4334, 4429,
	4525, 4625, 4726, 4829, 4935, 5043, 5154, 5266,
	5382, 5500, 5620, 5743, 5869, 5997, 6129, 6263,
};

static int hg1_seq_signed_dword(u32 value)
{
	return value & 0x80000000 ? -1 - (int)~value : (int)value;
}

static int hg1_seq_tx_erc_ready(struct hg1_seq_startup *start)
{
	unsigned int status;

	if (start->txsd_fsu_seen)
		return 0;
	hg1_seq_startup_write(start, 0x24d, 0xb0);
	if (hg1_seq_read_value(start, 0x31d, &status))
		return start->error;
	if (!(status & 0x04))
		return -EAGAIN;
	start->txsd_fsu_seen = true;
	return 0;
}

static int hg1_seq_tx_vmpd(struct hg1_seq_startup *start, bool patch, u32 *value)
{
	u32 adc, signal, offset, denominator;
	unsigned int latch;

	hg1_seq_startup_bits(start, 0x24a, 0x02, 0);
	if (hg1_seq_startup_write(start, 0x212, 0x62))
		return start->error;
	hg1_delay(start, 10000, 10000);
	hg1_seq_startup_bits(start, 0x212, 0x08, 0x08);
	if (hg1_seq_read_adc(start, 0x30e, &adc))
		return start->error;
	hg1_seq_startup_bits(start, 0x24a, 0x02, 0x02);
	if (patch) {
		hg1_seq_startup_bits(start, 0x27c, 0x20, 0);
		hg1_seq_startup_write(start, 0x241, 0x0c);
		if (hg1_seq_read_value(start, 0x27c, &latch))
			return start->error;
		hg1_seq_startup_write(start, 0x27c, (latch | 0x20) & 0xef);
	}
	if (hg1_seq_read_adc(start, 0x3b3, &signal))
		return start->error;
	if (!signal) {
		/* Stock stores zero here, then its TX conversion continues. This
		 * is an empty TX sample, not an I/O or cold-calibration failure. */
		*value = 0;
		return 0;
	}
	if (hg1_seq_read_adc(start, 0x314, &offset))
		return start->error;
	denominator = adc - offset;
	if (!denominator) {
		start->error = -ERANGE;
		return start->error;
	}
	*value = (u32)div_u64((u64)(u32)(signal - offset) * 1200, denominator);
	return hg1_seq_startup_bits(start, 0x212, 0x08, 0);
}

static int hg1_seq_tx_power_sample(struct hg1_seq_startup *start, bool patch, u32 *value)
{
	unsigned int mode, discard, gain;
	u32 raw = 0;
	int power, shift;

	if (patch)
		hg1_seq_startup_bits(start, 0x27c, 0x10, 0x10);
	hg1_seq_startup_bits(start, 0x24b, 0x0c, 0x08);
	if (hg1_seq_tx_vmpd(start, patch, &raw))
		return start->error;
	/* Signed DIV truncates toward zero; the following SRA rounds downward. */
	power = hg1_seq_signed_dword((raw - start->vmpd_value) * 1000) / 1374;
	power = power < 0 ? -1 - ((-1 - power) / 16) : power / 16;
	power += 50;
	if (hg1_seq_read_value(start, 0x246, &mode) ||
	    hg1_seq_read_value(start, 0x246, &discard))
		return start->error;
	if (power < 0) {
		*value = 0;
		return 0;
	}
	if (hg1_seq_read_value(start, 0x23a, &gain))
		return start->error;
	shift = gain < 64 ? 0 : min((gain - 32) / 32, 4U);
	mode >>= 6;
	if (mode == 1 || mode == 2)
		shift -= (int)mode;
	*value = shift < 0 ? (u32)power >> -shift : (u32)power << shift;
	return 0;
}

static int hg1_seq_tx_compensate(struct hg1_seq_startup *start,
				 const u8 *data, u32 *power)
{
	u32 reference = hg1_seq_file_word(data + 1524);
	u32 scaled = *power * 1000, difference, tenth;
	unsigned int gain, mode, discard;

	/* This read also occurs in stock when compensation is disabled. */
	if (hg1_seq_read_value(start, 0x23a, &gain))
		return start->error;
	if (!reference || !data[1509] || !scaled)
		return 0;
	reference *= hg1_seq_gain_factor[gain];
	reference /= hg1_seq_gain_factor[data[1509]];
	if (hg1_seq_read_value(start, 0x246, &mode) ||
	    hg1_seq_read_value(start, 0x246, &discard))
		return start->error;
	mode >>= 6;
	if (mode == 1 || mode == 2)
		reference >>= mode;
	if (scaled >= reference)
		return 0;
	difference = reference - scaled;
	tenth = reference / 10;
	if (difference > tenth && difference < tenth * 9)
		*power = (((difference << 2) / 5) + scaled) / 1000;
	return 0;
}

static int hg1_seq_tx_power_update(struct hg1_seq_startup *start,
				  const u8 *data, u32 *value)
{
	u64 sum = 0;
	u32 sample = 0, power, offset;
	unsigned int i;
	int ret, signed_offset;
	bool patch;

	if (!start->vmpd_value) {
		start->error = -ENODATA;
		return start->error;
	}
	/* These vendor command values read unrelated switch PRBS counters. */
	if (start->vmpd_value == 0x8290b1 || start->vmpd_value == 0x8290b2) {
		start->error = -ERANGE;
		return start->error;
	}
	patch = data[1500];
	if (patch) {
		ret = hg1_seq_tx_erc_ready(start);
		if (ret)
			return ret;
	}
	for (i = 0; i < 10; i++) {
		if (!patch) {
			ret = hg1_ddmi_checkpoint(start, HG1_DDMI_ADC);
			if (ret)
				return ret;
		}
		if (hg1_seq_tx_power_sample(start, patch, &sample))
			return start->error;
		sum += sample;
	}
	/* The guarded stock patch stays strict through all ten samples.
	 * Verify the ADC if the completed series is now too old to use. */
#if defined(__KERNEL__) || defined(HG1_TEST_DDMI_GUARD)
	if (patch && start->ddmi_guard)
		start->ddmi_guard->unit = HG1_DDMI_ADC;
#endif
	ret = hg1_ddmi_checkpoint(start, HG1_DDMI_PASSIVE);
	if (ret)
		return ret;
	power = div_u64(sum, 10);
	if (hg1_seq_tx_compensate(start, data, &power))
		return start->error;
	power *= 10;
	power *= hg1_seq_file_word(data + 1372);
	offset = hg1_seq_file_word(data + 1376) * 10;
	signed_offset = hg1_seq_signed_dword(offset);
	signed_offset = signed_offset < 0 ? -1 - ((-1 - signed_offset) / 32) : signed_offset / 32;
	power = (power >> 8) + (u32)signed_offset;
	ret = hg1_ddmi_checkpoint(start, HG1_DDMI_STRICT);
	if (ret)
		return ret;
	if (hg1_seq_ddmi_publish(start, RTL8290B_DDMI_TX_POWER, power))
		return start->error;
	*value = power;
	return 0;
}

int hg1_seq_tx_power_try(struct hg1_seq_startup *start,
			 const u8 *data, size_t size, u32 *value, bool *gate_busy)
{
	unsigned int gate;
	int ret;

	if (gate_busy)
		*gate_busy = false;
	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!start->cold_configured || !start->vmpd_calibrated || !value || data[1500] > 1)
		return -EINVAL;
	if (hg1_seq_read_value(start, 0x253, &gate))
		return start->error;
	if (gate & 0x10) {
		if (gate_busy)
			*gate_busy = true;
		return -EAGAIN;
	}
	return hg1_seq_tx_power_update(start, data, value);
}

int hg1_seq_tx_power_refresh(struct hg1_seq_startup *start,
			      const u8 *data, size_t size, u32 *value)
{
	return hg1_seq_tx_power_try(start, data, size, value, NULL);
}

static u32 hg1_seq_abs_word(u32 value)
{
	/* Lexra ABSR wraps INT_MIN; it does not saturate. */
	return value & 0x80000000 ? 0U - value : value;
}

static int hg1_seq_rx_code(struct hg1_seq_startup *start, u8 select, u32 *value)
{
	if (hg1_seq_startup_write(start, 0x212, select))
		return start->error;
	hg1_delay(start, 10000, 10000);
	hg1_seq_startup_bits(start, 0x212, 0x08, 0x08);
	return hg1_seq_read_u24(start, 0x30e, value);
}

static int hg1_seq_rx_voltage(struct hg1_seq_startup *start, const u8 *data,
			     bool compensated, u32 *voltage)
{
	u32 a, b, c, offset, reference, va, vc, delta, denominator;
	u32 cal_a = hg1_seq_file_word(data + 1392);
	u32 cal_b = hg1_seq_file_word(data + 1388);
	u32 cal_offset = hg1_seq_file_word(data + 1396);
	u64 numerator;

	if (hg1_seq_rx_code(start, 0x82, &a) || hg1_seq_rx_code(start, 0xc2, &b))
		return start->error;
	if (compensated) {
		if (hg1_seq_startup_bits(start, 0x212, 0x08, 0))
			return start->error;
		denominator = cal_a - cal_b;
		if (!denominator)
			goto invalid;
		/* Stock borrows into the high word before its unsigned 64-bit divide. */
		numerator = ((u64)b - cal_b) * 3300000;
		numerator += ((u64)a - cal_offset) * 3300 *
			     (u64)hg1_seq_signed_dword(hg1_seq_file_word(data + 1520));
		*voltage = div_u64(numerator, denominator);
		return 0;
	}
	if (hg1_seq_read_u24(start, 0x314, &offset) ||
	    hg1_seq_read_u24(start, 0x305, &reference) ||
	    hg1_seq_startup_bits(start, 0x212, 0x08, 0))
		return start->error;
	/* Stock takes a second ADC mutex bracket for the type-two reference. */
	hg1_seq_startup_bits(start, 0x24a, 0x02, 0);
	if (hg1_seq_rx_code(start, 0x62, &c) ||
	    hg1_seq_startup_bits(start, 0x24a, 0x02, 0x02))
		return start->error;
	denominator = reference - offset;
	if (!denominator)
		goto invalid;
	va = div_u64((u64)(u32)(a - offset) * 3300000, denominator);
	vc = div_u64((u64)(u32)(c - offset) * 3300000, denominator);
	denominator = hg1_seq_abs_word(c - a);
	if (!denominator)
		goto invalid;
	delta = hg1_seq_abs_word(vc - va);
	numerator = (u64)hg1_seq_signed_dword(delta) * (b >= a ? b - a : a - b);
	delta = div_u64(numerator, denominator);
	*voltage = b >= a ? va + delta : va - delta;
	return 0;
invalid:
	start->error = -ERANGE;
	return start->error;
}

static u32 hg1_seq_rx_resistance(const u8 *data)
{
	u32 value = (data[0] << 8) | data[1];

	return value < 100 ? 1000 : (u16)(value * 10);
}

static int hg1_seq_rx_power_sample(struct hg1_seq_startup *start,
				  const u8 *data, u32 *power)
{
	u32 calibration = hg1_seq_file_word(data + 1362);
	u32 voltage = 0, first, second, denominator, delta;
	unsigned int index, whole;
	int threshold = hg1_seq_signed_word((data[1510] << 8) | data[1511]);
	int hysteresis = hg1_seq_signed_word((data[1512] << 8) | data[1513]);
	bool compensated;

	if (hg1_seq_temperature_index(start, &index))
		return start->error;
	/* RX selects compensation using the unbiased whole temperature code. */
	whole = index + 233;
	compensated = calibration && hg1_seq_file_word(data + 1388) &&
		      hg1_seq_file_word(data + 1392) && hg1_seq_file_word(data + 1396) &&
		      hg1_seq_file_word(data + 1520) && (int)whole > threshold - hysteresis;
	if (hg1_seq_rx_voltage(start, data, compensated, &voltage))
		return start->error;
	if (voltage < calibration) {
		*power = 0;
		return 0;
	}
	first = hg1_seq_rx_resistance(data + 1503);
	second = hg1_seq_rx_resistance(data + 1505);
	denominator = first * second;
	if (!denominator) {
		start->error = -ERANGE;
		return start->error;
	}
	delta = hg1_seq_abs_word(voltage - calibration);
	*power = div_u64((u64)hg1_seq_signed_dword(delta) * ((first + second) * 1000),
			denominator);
	return 0;
}

static u32 hg1_seq_rx_calibrate(const u8 *data, u32 average)
{
	u32 divisor = average < 65536 ? 10 : 100;
	u32 x = average / divisor;
	u32 square = (x * x) / 1000;
	u64 quadratic = (u64)hg1_seq_signed_dword(hg1_seq_file_word(data + 1350));
	u32 combined;
	int offset, result;

	quadratic *= divisor * divisor;
	quadratic *= square;
	combined = div_u64(quadratic, 0x40000000);
	combined += divisor * ((x * hg1_seq_file_word(data + 1354)) >> 13);
	offset = hg1_seq_signed_dword(hg1_seq_file_word(data + 1358) * 1000) / 4096;
	combined += (u32)offset;
	result = hg1_seq_signed_dword(combined) / 100;
	if (!data[1541] && result < 11)
		result = 11;
	return (u32)result;
}

static int hg1_seq_rx_power_step(struct hg1_seq_startup *start, const u8 *data,
				 struct hg1_seq_rx_window *window, unsigned int budget,
				 u32 *value)
{
	u32 sample = 0;
	u64 sum = 0;
	unsigned int status, polarity, i, j;

	if (hg1_seq_read_value(start, 0x383, &status) ||
	    hg1_seq_read_value(start, 0x25e, &polarity))
		return start->error;
	/* Loss during acquisition discards the window and publishes zero. */
	if (((status >> 2) & 1) != (polarity & 1)) {
		while (window->count < HG1_SEQ_RX_SAMPLES && budget--) {
			if (hg1_seq_rx_power_sample(start, data, &sample))
				return start->error;
			for (j = window->count; j && window->samples[j - 1] > sample; j--)
				window->samples[j] = window->samples[j - 1];
			window->samples[j] = sample;
			window->count++;
		}
		if (window->count < HG1_SEQ_RX_SAMPLES)
			return -EINPROGRESS;
		for (i = 5; i < HG1_SEQ_RX_SAMPLES - 5; i++)
			sum += window->samples[i];
		sample = hg1_seq_rx_calibrate(data, div_u64(sum, HG1_SEQ_RX_SAMPLES - 10));
	}
	if (hg1_seq_ddmi_publish(start, RTL8290B_DDMI_RX_POWER, sample))
		return start->error;
	*value = sample;
	return 0;
}

int hg1_seq_rx_power_refresh(struct hg1_seq_startup *start,
			      const u8 *data, size_t size, u32 *value)
{
	struct hg1_seq_rx_window window = {};
	unsigned int gate;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!start->cold_configured || !value)
		return -EINVAL;
	if (hg1_seq_read_value(start, 0x253, &gate))
		return start->error;
	if (gate & 0x10)
		return -EAGAIN;
	return hg1_seq_rx_power_step(start, data, &window, HG1_SEQ_RX_SAMPLES, value);
}

int hg1_seq_ddmi_step(struct hg1_seq_startup *start, const u8 *data, size_t size,
		      struct hg1_seq_ddmi_work *work, unsigned int rx_budget,
		      struct hg1_seq_ddmi_result *result)
{
	struct hg1_seq_ddmi_result next = {};
	unsigned int gate, logging;
	int ret;

	ret = hg1_seq_startup_check(start, data, size);
	if (ret)
		return ret;
	if (!start->cold_configured || !start->post_cold_configured ||
	    !start->vmpd_calibrated || !result || start->ddmi_phase > 1 || data[1500] > 1 ||
	    !work || !rx_budget || work->rx.count > HG1_SEQ_RX_SAMPLES)
		return -EINVAL;
	ret = hg1_ddmi_checkpoint(start, HG1_DDMI_PASSIVE);
	if (ret)
		return ret;
	if (hg1_seq_read_value(start, 0x253, &gate))
		return start->error;
	ret = hg1_ddmi_checkpoint(start, HG1_DDMI_PASSIVE);
	if (ret)
		return ret;
	if (gate & 0x10) {
		memset(work, 0, sizeof(*work));
		return -EAGAIN;
	}
	if (!work->active) {
		/* Stock reads this nibble once for logging. */
		if (hg1_seq_read_value(start, 0x268, &logging))
			return start->error;
		ret = hg1_ddmi_checkpoint(start, HG1_DDMI_STRICT);
		if (ret)
			return ret;
		ret = hg1_seq_tx_power_update(start, data, &work->tx_power);
		if (ret)
			return ret;
		ret = hg1_ddmi_checkpoint(start, HG1_DDMI_PASSIVE);
		if (ret)
			return ret;
		hg1_delay(start, 10000, 10000);
		if (start->error)
			return start->error;
		work->active = true;
	}
	ret = hg1_ddmi_checkpoint(start, HG1_DDMI_STRICT);
	if (ret)
		return ret;
	ret = hg1_seq_rx_power_step(start, data, &work->rx, rx_budget, &next.rx_power);
	if (ret == -EINPROGRESS)
		return ret;
	next.tx_power = work->tx_power;
	memset(work, 0, sizeof(*work));
	if (ret)
		return ret;
	next.channels = BIT(RTL8290B_DDMI_TX_POWER) | BIT(RTL8290B_DDMI_RX_POWER);
	if (!start->ddmi_phase) {
		ret = hg1_seq_ddmi_channel_refresh(start, data, RTL8290B_DDMI_BIAS,
						  &next.bias);
		if (ret)
			return ret;
		ret = hg1_seq_ddmi_channel_refresh(start, data, RTL8290B_DDMI_TEMPERATURE,
						  &next.temperature);
		next.channels |= BIT(RTL8290B_DDMI_BIAS) | BIT(RTL8290B_DDMI_TEMPERATURE);
	} else {
		ret = hg1_seq_ddmi_channel_refresh(start, data, RTL8290B_DDMI_VCC, &next.vcc);
		next.channels |= BIT(RTL8290B_DDMI_VCC);
	}
	if (ret)
		return ret;
	*result = next;
	start->ddmi_phase ^= 1;
	return 0;
}

int hg1_seq_ddmi_cycle(struct hg1_seq_startup *start, const u8 *data, size_t size,
		       struct hg1_seq_ddmi_result *result)
{
	struct hg1_seq_ddmi_work work = {};

	return hg1_seq_ddmi_step(start, data, size, &work, HG1_SEQ_RX_SAMPLES, result);
}
