/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <linux/errno.h>
#include <stdio.h>
#include <string.h>

#include "gpon_omci_huawei.h"
#include "gpon_omci_me.h"
#include "hwio.h"
#include "rtl9602c_uni_qos.h"

#define QMAP_0 0x1c0b0
#define QMAP_1 0x1c0b4
#define PORT_GROUPS 0x1c0c0
#define WEIGHT0 0x2d824
#define WEIGHT1_3 0x2d838
#define WEIGHT4_6 0x2d83c
#define WEIGHT7 0x2d840
#define QUEUE_TYPES 0x2d860
#define WORDS (0x2d870 / 4)

struct switch_model {
	u32 registers[WORDS];
	unsigned int writes, fail_after;
	bool break_restore;
};

static struct switch_model model;
static u32 before[WORDS];
static struct rtl9602c_uni_qos owner;
static const struct omci_huawei_qos request = {
	.uni = 0x0101,
	.enabled = true,
	.map_override = true,
	.queue = { 7, 6, 5, 4, 3, 2, 1, 0 },
	.weight = { 51, 25, 5, 4, 4, 20, 1, 0 },
};

static u32 read_reg(void *context, u32 offset)
{
	struct switch_model *sw = context;

	assert(offset % 4 == 0 && offset / 4 < WORDS);
	return sw->registers[offset / 4];
}

static void write_reg(void *context, u32 offset, u32 word)
{
	struct switch_model *sw = context;

	assert(offset % 4 == 0 && offset / 4 < WORDS);
	assert(offset == QMAP_1 || offset == PORT_GROUPS || offset == WEIGHT0 ||
	       offset == WEIGHT1_3 || offset == WEIGHT4_6 || offset == WEIGHT7 ||
	       offset == QUEUE_TYPES);
	sw->writes++;
	if (sw->fail_after && sw->writes == sw->fail_after) {
		if (sw->break_restore)
			sw->registers[offset / 4] = 0;
		return;
	}
	if (sw->break_restore && sw->writes > sw->fail_after)
		return;
	sw->registers[offset / 4] = word;
}

static const struct hwio io = { .rd = read_reg, .wr = write_reg, .ctx = &model };

static bool apply_huawei(void *context, const struct omci_huawei_update *update)
{
	struct rtl9602c_uni_qos *state = context;

	return !update->set_date && update->set_qos &&
	       update->qos.uni == 0x0101 &&
	       rtl9602c_uni_qos_apply(state, &io, 1, &update->qos) == 0;
}

static void reset(u32 groups)
{
	memset(&model, 0, sizeof(model));
	model.registers[QMAP_0 / 4] = 0x55fac688;
	model.registers[QMAP_1 / 4] = 0xfaffff00;
	model.registers[PORT_GROUPS / 4] = 0x43210000 | groups;
	model.registers[WEIGHT0 / 4] = 0x0002a987;
	model.registers[WEIGHT1_3 / 4] = 0x80010000;
	model.registers[WEIGHT4_6 / 4] = 0xc0010020;
	model.registers[WEIGHT7 / 4] = 0xa5610100;
	model.registers[QUEUE_TYPES / 4] = 0x13578000;
	memcpy(before, model.registers, sizeof(before));
	memset(&owner, 0, sizeof(owner));
}

static void check_omci_updates(void)
{
	static const struct omci_huawei_apply ops = { .context = &owner, .update = apply_huawei };
	static const u8 enable[] = { 3, 0, 0, 0 };
	struct omci_huawei mib;
	u16 unsupported, failed;

	reset(0xe0);
	omci_huawei_reset(&mib, NULL, 0);
	model.fail_after = 2;
	assert(omci_huawei_set(&mib, OMCI_ME_HUAWEI_UNI_QOS, 0x0101, OMCI_ATTR_BIT(2),
			      enable, sizeof(enable), &ops, &unsupported, &failed) == OMCI_RC_ATTR_FAILED);
	assert(failed == OMCI_ATTR_BIT(2) && !unsupported && !owner.active);
	assert(memcmp(before, model.registers, sizeof(before)) == 0);
	assert(omci_huawei_release(&mib, &ops));
	model.fail_after = 0;
	assert(omci_huawei_set(&mib, OMCI_ME_HUAWEI_UNI_QOS, 0x0101, OMCI_ATTR_BIT(2),
			      enable, sizeof(enable), &ops, &unsupported, &failed) == OMCI_RC_OK);
	assert(owner.active && model.registers[QUEUE_TYPES / 4] == 0x135780ff);
	assert(omci_huawei_weight_set(&mib, 0, 25, &ops));
	assert(model.registers[WEIGHT0 / 4] == 0x0005a987);
	assert(mib.ds_weights[0] == 25);
	assert(omci_huawei_release(&mib, &ops));
	assert(!owner.active && memcmp(before, model.registers, sizeof(before)) == 0);
}

int main(void)
{
	struct omci_huawei_qos neutral = request;
	struct omci_huawei_qos disable = { .uni = 0x0101 };
	unsigned int writes, i;

	neutral.map_override = false;
	reset(0xe0);
	assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &disable) == 0 && model.writes == 0);
	assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &request) == 0);
	writes = model.writes;
	assert(owner.active && owner.override_group == 1);
	assert(model.registers[QMAP_0 / 4] == before[QMAP_0 / 4]);
	assert(model.registers[QMAP_1 / 4] == 0xfa053977);
	assert(model.registers[PORT_GROUPS / 4] == 0x432100e4);
	assert(model.registers[WEIGHT0 / 4] == 0x0033a987);
	assert(model.registers[WEIGHT1_3 / 4] == (0x80000000 | 25 | 5 << 10 | 4 << 20));
	assert(model.registers[WEIGHT4_6 / 4] == (0xc0000000 | 4 | 20 << 10 | 1 << 20));
	assert(model.registers[WEIGHT7 / 4] == before[WEIGHT7 / 4]);
	assert(model.registers[QUEUE_TYPES / 4] == 0x1357807f);
	assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &request) == 0 && model.writes == writes);
	assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &neutral) == 0 && owner.active);
	assert(model.registers[QMAP_1 / 4] == before[QMAP_1 / 4]);
	assert(model.registers[PORT_GROUPS / 4] == before[PORT_GROUPS / 4]);
	assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &disable) == 0 && !owner.active);
	assert(memcmp(before, model.registers, sizeof(before)) == 0);

	/* A group already exclusive to port 1 can be changed in place. */
	reset(0xe4);
	assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &request) == 0);
	assert(owner.original_group == 1 && owner.override_group == 1);
	assert(model.registers[PORT_GROUPS / 4] == before[PORT_GROUPS / 4]);
	assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &disable) == 0);
	assert(memcmp(before, model.registers, sizeof(before)) == 0);

	for (i = 1; i <= writes; i++) {
		reset(0xe0);
		model.fail_after = i;
		assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &request) == -EIO);
		assert(!owner.active && !owner.rollback_failed);
		assert(memcmp(before, model.registers, sizeof(before)) == 0);
	}

	reset(0xe0);
	assert(rtl9602c_uni_qos_apply(&owner, &io, 2, &request) == -EINVAL);
	assert(model.writes == 0);
	model.fail_after = 2;
	model.break_restore = true;
	assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &request) == -EUCLEAN);
	assert(owner.rollback_failed && !owner.active);
	assert(rtl9602c_uni_qos_apply(&owner, &io, 1, &disable) == -EUCLEAN);
	check_omci_updates();
	puts("RTL9602C UNI QoS transactions passed");
	return 0;
}
