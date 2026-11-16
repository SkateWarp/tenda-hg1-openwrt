/* SPDX-License-Identifier: GPL-2.0-or-later */
/* HG1 downstream observations, not a per-flow retirement acknowledgement.
 * The caller holds bosa_lock and FSM exclusion. Reads exclude packet data,
 * indirect selectors, interrupt deltas and maximum-counter clear requests.
 * Hardware can advance between reads; retain both occupancy observations. */
#define LUNA_DS_OBS_QUEUES 3
#define LUNA_DS_OBS_PAGE_MASK 0x1fffu

struct luna_ds_usage_sample {
	u32 sram_pages, dram_pages, descriptor_valid;
};

struct luna_ds_register_sample {
	struct luna_ds_usage_sample before, after;
	u32 queue_current[LUNA_DS_OBS_QUEUES];
	u32 queue_peak[LUNA_DS_OBS_QUEUES];
	u32 buffer_enabled, init_ready;
};

static void luna_ds_decode_usage(u32 word, struct luna_ds_usage_sample *out)
{
	out->sram_pages = word & LUNA_DS_OBS_PAGE_MASK;
	out->dram_pages = (word >> 16) & LUNA_DS_OBS_PAGE_MASK;
	out->descriptor_valid = word >> 31;
}

static bool luna_ds_sample_registers(struct luna_ds_register_sample *out)
{
	struct luna_ds_register_sample sample = { 0 };
	unsigned int i;
	u32 word;

	if (!out || !luna_hg1 || !READ_ONCE(luna_driver_ready) ||
	    !READ_ONCE(luna_activation_ready) || READ_ONCE(luna_stopping) ||
	    READ_ONCE(luna_nic_reset_pending))
		return false;
	sample.buffer_enabled = pi_rd(PI_PONIP_CTL_DS) & 1;
	sample.init_ready = pi_rd(PI_PON_IPSTS_DS) & 1;
	luna_ds_decode_usage(pi_rd(PI_PON_DSC_USAGE_DS), &sample.before);
	/* The pinned HG1 descriptors contain three contiguous queue words.
	 * This is not a generic four-value interpretation of a two-bit map. */
	for (i = 0; i < LUNA_DS_OBS_QUEUES; i++) {
		word = pi_rd(PI_PON_DS_PBO_PAGE_Q0 + i * 4);
		sample.queue_current[i] = word & LUNA_DS_OBS_PAGE_MASK;
		sample.queue_peak[i] = (word >> 13) & LUNA_DS_OBS_PAGE_MASK;
	}
	luna_ds_decode_usage(pi_rd(PI_PON_DSC_USAGE_DS), &sample.after);
	*out = sample;
	return true;
}
