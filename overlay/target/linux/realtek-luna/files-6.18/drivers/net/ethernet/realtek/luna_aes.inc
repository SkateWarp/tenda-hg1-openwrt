/* SPDX-License-Identifier: GPL-2.0-or-later */
/* RTL9602C key register transactions, serialized by luna_fsm_lock.
 * See tools/tenda-hg1/AES-KEY-LIFECYCLE.md for register evidence and limits. */
#define LUNA_AES_FRAME_MASK 0x3fffffffu
#define LUNA_AES_CANCEL_FAULT BIT(0)
#define LUNA_AES_LOAD_FAULT BIT(1)
#define LUNA_AES_ARM_FAULT BIT(2)
static u32 luna_aes_faults;
static u32 luna_aes_park_frame;
static bool luna_aes_parked;
static bool luna_aes_arm_valid;
static bool luna_aes_key_fresh;
static u32 luna_aes_armed_frame;
static bool luna_aes_recovery_hold;

enum luna_aes_arm_result {
	LUNA_AES_ARM_INTACT,
	LUNA_AES_ARM_RELOAD,
	LUNA_AES_ARM_UNCERTAIN,
};

static void luna_aes_fault(u32 bit, bool failed)
{
	WRITE_ONCE(luna_aes_faults, failed ? luna_aes_faults | bit :
		   luna_aes_faults & ~bit);
}

static void luna_aes_recovery_start(void)
{
	/* Keep CPU admission closed after parking clears ARM and staging clears
	 * LOAD. A new verified OLT schedule must finish this protocol recovery. */
	WRITE_ONCE(luna_aes_recovery_hold, true);
	luna_aes_arm_valid = false;
	luna_aes_fault(LUNA_AES_LOAD_FAULT | LUNA_AES_ARM_FAULT, true);
}

/* This advances expected protocol state, not an observed physical bank ID.
 * It relies on the same comparator/role contract as an ordinary rekey. */
static void luna_aes_recovery_poll(struct gpon_ploam *o)
{
	u32 age;

	if (!luna_aes_recovery_hold || !luna_aes_arm_valid || luna_aes_faults ||
	    o->aes_switch_time != luna_aes_armed_frame ||
	    !READ_ONCE(luna_activation_ready))
		return;
	if ((gpon_rd(GPON_AES_KEY_SWITCH_TIME) & LUNA_AES_FRAME_MASK) !=
	    luna_aes_armed_frame) {
		luna_aes_recovery_start();
		gpon_ploam_key_uncertain(o);
		luna_data_offload_block();
		return;
	}
	age = (gpon_rd(GPON_GTC_DS_SUPERFRAME_CNT) - luna_aes_armed_frame) &
	      LUNA_AES_FRAME_MASK;
	if (age && age < (1u << 29))
		WRITE_ONCE(luna_aes_recovery_hold, false);
}

static bool luna_aes_park_valid(void)
{
	u32 now, age;

	if (!READ_ONCE(luna_activation_ready) || !luna_aes_parked)
		return false;
	now = gpon_rd(GPON_GTC_DS_SUPERFRAME_CNT) & LUNA_AES_FRAME_MASK;
	age = (now - luna_aes_park_frame) & LUNA_AES_FRAME_MASK;
	return age && age < (1u << 29) &&
	       (gpon_rd(GPON_AES_KEY_SWITCH_TIME) & LUNA_AES_FRAME_MASK) ==
	       luna_aes_park_frame;
}

/* There is no evidenced comparator-disable operation here. Park it at the
 * preceding superframe, using the same counter/register identified by ODI.
 * Readback and a second counter sample reject a dropped write or an observed
 * backwards jump. The common service refreshes parking while awaiting a new
 * switch time. This is not proof of a physical bank-switch interrupt. */
static int gpon_aes_cancel_switch(void)
{
	u32 now;
	int ret;

	/* A cancelled or superseded generation cannot later release recovery
	 * merely because its old scheduled frame passes. */
	luna_aes_arm_valid = false;
	if (!READ_ONCE(luna_activation_ready)) {
		luna_aes_fault(LUNA_AES_CANCEL_FAULT, true);
		return -EAGAIN;
	}
	/* Refreshing our already checked past comparator is not a new key
	 * transition. Do not repeatedly withdraw acceleration while the OLT
	 * has not yet supplied its switching time. */
	if (!luna_aes_park_valid() ||
	    (luna_aes_faults & (LUNA_AES_CANCEL_FAULT | LUNA_AES_ARM_FAULT))) {
		ret = luna_data_offload_block();
		if (ret) {
			luna_aes_fault(LUNA_AES_CANCEL_FAULT, true);
			return ret;
		}
		/* Admission must already be closed while a possibly effective
		 * write is awaiting its confirmation, not only after failure. */
		luna_aes_fault(LUNA_AES_CANCEL_FAULT, true);
	}
	now = gpon_rd(GPON_GTC_DS_SUPERFRAME_CNT) & LUNA_AES_FRAME_MASK;

	luna_aes_parked = true;
	luna_aes_park_frame = (now - 1) & LUNA_AES_FRAME_MASK;
	gpon_field(GPON_AES_KEY_SWITCH_TIME, 29, 0, luna_aes_park_frame);
	if (!luna_aes_park_valid()) {
		luna_aes_parked = false;
		luna_aes_fault(LUNA_AES_CANCEL_FAULT, true);
		return -EIO;
	}
	luna_aes_fault(LUNA_AES_CANCEL_FAULT | LUNA_AES_ARM_FAULT, false);
	return 0;
}

static int gpon_aes_stage_key(const u8 *key)
{
	unsigned int idx, i;
	int ret;

	luna_aes_fault(LUNA_AES_LOAD_FAULT, true);
	luna_aes_key_fresh = false;
	if (!luna_aes_park_valid())
		return -EAGAIN;
	ret = luna_data_offload_block();
	if (ret)
		return ret;
	if (!luna_aes_park_valid())
		return -EAGAIN;
	gpon_wr(0x3010, 0);
	gpon_wr(0x3010, BIT(15)); /* request the vendor inactive-key write role */
	if (gpon_rd(0x3010) & BIT(14))
		return -EIO;
	for (idx = 0; idx < 8; idx++) {
		u32 word = ((u32)key[2 * idx] << 8) | key[2 * idx + 1];

		/* The stock SDK writes the low sixteen bits, preserving the rest. */
		gpon_field(0x3024, 15, 0, word);
		/* On the HG1 the data port does not echo the value written.
		 * The indexed command below reports completion for each word.
		 */
		if (!luna_hg1 && (gpon_rd(0x3024) & 0xffff) != word)
			return -EIO;
		gpon_wr(0x3020, idx);
		gpon_wr(0x3020, idx | BIT(15));
		for (i = 0; i < 200; i++) {
			if (gpon_rd(0x3020) & BIT(14))
				break;
			udelay(5);
		}
		/* Completion may have arrived during the last permitted delay.
		 * Sample once more without extending the 1000-us delay budget. */
		if (i == 200 && !(gpon_rd(0x3020) & BIT(14)))
			return -ETIMEDOUT;
		if ((gpon_rd(0x3020) & 7) != idx || !luna_aes_park_valid())
			return -EIO;
	}
	luna_aes_fault(LUNA_AES_LOAD_FAULT, false);
	luna_aes_key_fresh = true;
	return 0;
}

static int gpon_aes_arm_switch(u32 frame, enum luna_aes_arm_result *result)
{
	u32 distance;
	int ret;

	*result = LUNA_AES_ARM_INTACT;
	/* Initial input rejection has no hardware effect. If the time expires
	 * during closure, keep the comparator but retain the requested cleanup. */
	if (!READ_ONCE(luna_activation_ready))
		return -EAGAIN;
	if (frame & ~LUNA_AES_FRAME_MASK)
		return -EINVAL;
	distance = (frame - gpon_rd(GPON_GTC_DS_SUPERFRAME_CNT)) & LUNA_AES_FRAME_MASK;
	if (!distance || distance >= (1u << 29))
		return -ETIME;
	if (luna_aes_faults & (LUNA_AES_LOAD_FAULT | LUNA_AES_CANCEL_FAULT))
		return -EAGAIN;
	/* Another distinct time may follow an already executed switch. Reload
	 * the reported key into the inactive role before issuing another toggle.
	 * Invalid input above retains the previous hardware and software plan. */
	if (!luna_aes_key_fresh) {
		luna_aes_recovery_start();
		*result = LUNA_AES_ARM_RELOAD;
		return -EAGAIN;
	}
	ret = luna_data_offload_block();
	if (ret) {
		luna_aes_fault(LUNA_AES_ARM_FAULT, true);
		return ret;
	}
	/* Revalidate after acquiring the atomic gate; a comparator write must
	 * not install a time that elapsed during concurrent gate activity. */
	distance = (frame - gpon_rd(GPON_GTC_DS_SUPERFRAME_CNT)) & LUNA_AES_FRAME_MASK;
	if (!distance || distance >= (1u << 29))
		return -ETIME;
	/* From this write onward, an error describes an uncertain comparator
	 * transaction and must close data admission until confirmed recovery. */
	luna_aes_fault(LUNA_AES_ARM_FAULT, true);
	luna_aes_parked = false;
	luna_aes_key_fresh = false;
	gpon_field(GPON_AES_KEY_SWITCH_TIME, 29, 0, frame);
	if ((gpon_rd(GPON_AES_KEY_SWITCH_TIME) & LUNA_AES_FRAME_MASK) != frame) {
		luna_aes_recovery_start();
		*result = LUNA_AES_ARM_UNCERTAIN;
		return -EIO;
	}
	distance = (frame - gpon_rd(GPON_GTC_DS_SUPERFRAME_CNT)) & LUNA_AES_FRAME_MASK;
	if (!distance || distance >= (1u << 29)) {
		luna_aes_recovery_start();
		*result = LUNA_AES_ARM_UNCERTAIN;
		return -ETIME;
	}
	luna_aes_fault(LUNA_AES_ARM_FAULT, false);
	luna_aes_armed_frame = frame;
	luna_aes_arm_valid = true;
	return 0;
}
