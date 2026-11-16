/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Passive metadata only. KEY_USE_IND's bank semantics remain unqualified;
 * never use this sample to publish a successful key switch. The caller holds
 * FSM exclusion and keeps the GPON block powered for the complete read.
 * Deliberately exclude the key-data register and interrupt delta registers. */
struct luna_aes_register_sample {
	u32 frame_before, frame_after, comparator;
	u8 key_use_ind, config_active, write_complete;
};

static bool luna_aes_sample_registers(struct luna_aes_register_sample *out)
{
	struct luna_aes_register_sample sample = { 0 };
	u32 config, index;

	if (!out || !READ_ONCE(luna_activation_ready))
		return false;
	sample.frame_before = gpon_rd(GPON_GTC_DS_SUPERFRAME_CNT) & LUNA_AES_FRAME_MASK;
	config = gpon_rd(0x3010);
	index = gpon_rd(0x3020);
	sample.comparator = gpon_rd(GPON_AES_KEY_SWITCH_TIME) & LUNA_AES_FRAME_MASK;
	sample.frame_after = gpon_rd(GPON_GTC_DS_SUPERFRAME_CNT) & LUNA_AES_FRAME_MASK;
	sample.key_use_ind = !!(index & BIT(7));
	sample.config_active = !!(config & BIT(14));
	sample.write_complete = !!(index & BIT(14));
	*out = sample;
	return true;
}
