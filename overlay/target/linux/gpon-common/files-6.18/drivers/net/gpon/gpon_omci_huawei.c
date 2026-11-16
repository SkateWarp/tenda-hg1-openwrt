// SPDX-License-Identifier: GPL-2.0-or-later
#include <linux/stddef.h>
#include <linux/string.h>

#include "gpon_omci_core.h"
#include "gpon_omci_huawei.h"

struct huawei_me {
	u16 cls;
	u16 inst;
	u16 offset;
	u8 attr[16];
};

static const struct huawei_me huawei_me[] = {
	{ OMCI_ME_HUAWEI_ABILITY, 0, offsetof(struct omci_huawei, ability),
	  { 4, 2, 2, 2, 2, 2, 1, 4, 3, 1, 1, 1, 1, 4, 6, 2 } },
	{ OMCI_ME_HUAWEI_UNI_QOS, 0x0101, offsetof(struct omci_huawei, uni_qos),
	  { 2, 4, 4 } },
	{ OMCI_ME_HUAWEI_DESCRIPTION, 0, offsetof(struct omci_huawei, description),
	  { 1, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25 } },
};

#define HUAWEI_ATTRS 16
#define HUAWEI_UPLOAD_BYTES 26
#define HUAWEI_PQ_MODE 0x03000000u
/* Offsets of ME 350 attributes 8, 9 and 15, and ME 370 attribute 2. */
#define HUAWEI_DATE_OFFSET 15
#define HUAWEI_TIME_OFFSET 19
#define HUAWEI_MAPPING_OFFSET 30
#define HUAWEI_MODE_OFFSET 2

static const struct huawei_me *huawei_find(u16 cls)
{
	unsigned int i;

	for (i = 0; i < sizeof(huawei_me) / sizeof(huawei_me[0]); i++)
		if (huawei_me[i].cls == cls)
			return &huawei_me[i];
	return NULL;
}

bool omci_huawei_class(u16 cls)
{
	return huawei_find(cls) != NULL;
}

bool omci_huawei_instance(u16 cls, u16 inst)
{
	const struct huawei_me *me = huawei_find(cls);

	return me && me->inst == inst;
}

bool omci_huawei_inst_next(u16 *cls, u16 *inst)
{
	const struct huawei_me *best = NULL;
	unsigned int i;

	for (i = 0; i < sizeof(huawei_me) / sizeof(huawei_me[0]); i++) {
		const struct huawei_me *m = &huawei_me[i];

		if ((m->cls > *cls || (m->cls == *cls && m->inst > *inst)) &&
		    (!best || m->cls < best->cls ||
		     (m->cls == best->cls && m->inst < best->inst)))
			best = m;
	}
	if (!best)
		return false;
	*cls = best->cls;
	*inst = best->inst;
	return true;
}

void omci_huawei_reset(struct omci_huawei *state, const u8 *model, size_t len)
{
	/* Both Tenda versions use these initialized fields. The product string
	 * is formed locally from the configured equipment identity.
	 */
	static const struct omci_huawei initial = {
		.ability = { [0] = 0x00, [1] = 0x02, [2] = 0x01, [3] = 0x02,
			    [10] = 0x02, [11] = 0x58, [12] = 0x01,
			    [26] = 0x01, [27] = 0x08, [28] = 0x01, [29] = 0x08,
			    [30] = 0x05, [31] = 0x39, [32] = 0x77,
			    [33] = 0x05, [34] = 0x39, [35] = 0x77 },
		.uni_qos = { 0x02, 0x01 },
		.ds_weights = { 1, 1, 1, 1, 1, 1, 1, 1 },
	};
	static const char prefix[] = "GPON terminal";
	u8 *description = state->description + 1;
	size_t text = sizeof(prefix) - 1;
	size_t i;

	*state = initial;
	memcpy(description, prefix, text);
	for (i = 0; model && i < len && model[i] >= 0x20 && model[i] <= 0x7e; i++) {
		if (text + 1 >= sizeof(state->description) - 1)
			break;
		if (i == 0)
			description[text++] = ' ';
		description[text++] = model[i];
	}
	state->description[0] = (text + OMCI_HUAWEI_PART_BYTES - 1) / OMCI_HUAWEI_PART_BYTES;
}

u8 omci_huawei_attribute_width(u16 cls, u8 attr)
{
	const struct huawei_me *me = huawei_find(cls);

	return me && attr && attr <= HUAWEI_ATTRS ? me->attr[attr - 1] : 0;
}

u8 omci_huawei_get(const struct omci_huawei *state, u16 cls, u16 inst,
		   u16 mask, u8 *out, size_t len, u16 *served, u16 *known)
{
	const struct huawei_me *me = huawei_find(cls);
	const u8 *row;
	unsigned int i, pos = 0;

	*served = *known = 0;
	if (!me)
		return OMCI_RC_UNKNOWN_ME;
	if (me->inst != inst)
		return OMCI_RC_UNKNOWN_INST;
	row = (const u8 *)state + me->offset;
	for (i = 0; i < HUAWEI_ATTRS && me->attr[i]; i++) {
		u16 bit = OMCI_ATTR_BIT(i + 1);
		u8 width = me->attr[i];

		*known |= bit;
		if (mask & bit && width <= len - pos) {
			memcpy(out + pos, row, width);
			pos += width;
			*served |= bit;
		}
		row += width;
	}
	return (mask & ~*served) ? OMCI_RC_ATTR_FAILED : OMCI_RC_OK;
}

static bool huawei_clock_valid(const struct omci_huawei_date *date)
{
	static const u8 days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	u8 max_day;

	if (date->year > 9999 || date->month > 12 || date->day > 31 ||
	    date->hour > 23 || date->minute > 59)
		return false;
	if (!date->year || !date->month || !date->day)
		return true;
	max_day = days[date->month - 1];
	if (date->month == 2 && !(date->year % 4) &&
	    (date->year % 100 || !(date->year % 400)))
		max_day++;
	return date->year >= 1970 && date->day <= max_day;
}

static bool huawei_clock_update(const u8 *row, struct omci_huawei_update *update)
{
	const u8 *date = row + HUAWEI_DATE_OFFSET;
	const u8 *time = row + HUAWEI_TIME_OFFSET;
	struct omci_huawei_date value = { (u16)(date[0] << 8 | date[1]),
					 date[2], date[3], time[0], time[1] };

	if (!huawei_clock_valid(&value))
		return false;
	if (value.year && value.month && value.day) {
		update->date = value;
		update->set_date = true;
	}
	return true;
}

static bool huawei_qos_enabled(const u8 *row)
{
	/* This is the one stored value the stock update uses to apply QoS. */
	return row[HUAWEI_MODE_OFFSET] == HUAWEI_PQ_MODE >> 24 &&
	       !row[HUAWEI_MODE_OFFSET + 1] && !row[HUAWEI_MODE_OFFSET + 2] &&
	       !row[HUAWEI_MODE_OFFSET + 3];
}

static void huawei_qos_update(const u8 *row, const u8 *ability, const u8 weights[8],
			      struct omci_huawei_update *update)
{
	const u8 *packed = ability + HUAWEI_MAPPING_OFFSET + 3;
	u32 map = (u32)packed[0] << 16 | (u32)packed[1] << 8 | packed[2];
	struct omci_huawei_qos *qos = &update->qos;
	unsigned int i;

	update->set_qos = true;
	qos->enabled = huawei_qos_enabled(row);
	qos->uni = 0x0101;
	qos->map_override = qos->enabled && map != 0x053977;
	for (i = 0; i < sizeof(qos->queue); i++) {
		if (qos->map_override)
			qos->queue[i] = (map >> (21 - 3 * i)) & 7;
		qos->weight[i] = weights[i] > 20 ? weights[i] / 5 : weights[i];
	}
}

bool omci_huawei_active_qos(const struct omci_huawei *state, struct omci_huawei_qos *qos)
{
	struct omci_huawei_update update = {};

	if (!huawei_qos_enabled(state->uni_qos))
		return false;
	huawei_qos_update(state->uni_qos, state->ability, state->ds_weights, &update);
	*qos = update.qos;
	return true;
}

bool omci_huawei_release(const struct omci_huawei *state,
			const struct omci_huawei_apply *apply)
{
	struct omci_huawei_update update = {
		.set_qos = true,
		.qos = { .uni = 0x0101 },
	};

	if (!huawei_qos_enabled(state->uni_qos))
		return true;
	return apply && apply->update && apply->update(apply->context, &update);
}

bool omci_huawei_weight_set(struct omci_huawei *state, unsigned int queue, u8 weight,
			  const struct omci_huawei_apply *apply)
{
	struct omci_huawei_update update = {};
	u8 weights[sizeof(state->ds_weights)];

	if (queue >= sizeof(weights))
		return false;
	if (state->ds_weights[queue] == weight)
		return true;
	if (huawei_qos_enabled(state->uni_qos)) {
		memcpy(weights, state->ds_weights, sizeof(weights));
		weights[queue] = weight;
		huawei_qos_update(state->uni_qos, state->ability, weights, &update);
		if (!apply || !apply->update || !apply->update(apply->context, &update))
			return false;
	}
	state->ds_weights[queue] = weight;
	return true;
}

u8 omci_huawei_set(struct omci_huawei *state, u16 cls, u16 inst, u16 mask,
		   const u8 *in, size_t len, const struct omci_huawei_apply *apply,
		   u16 *unsupported, u16 *failed)
{
	const struct huawei_me *me = huawei_find(cls);
	struct omci_huawei_update update = {};
	u8 next[sizeof(state->description)], *row;
	unsigned int i, pos = 0, size = 0, need = 0;
	u16 known = 0;

	*unsupported = *failed = 0;
	if (!me)
		return OMCI_RC_UNKNOWN_ME;
	if (inst != me->inst)
		return OMCI_RC_UNKNOWN_INST;
	for (i = 0; i < HUAWEI_ATTRS && me->attr[i]; i++) {
		u16 bit = OMCI_ATTR_BIT(i + 1);

		known |= bit;
		if (mask & bit)
			need += me->attr[i];
		size += me->attr[i];
	}
	*unsupported = mask & ~known;
	if (*unsupported || need > len || (need && !in))
		goto reject;
	row = (u8 *)state + me->offset;
	memcpy(next, row, size);
	for (i = 0, size = 0; i < HUAWEI_ATTRS && me->attr[i]; i++) {
		u8 width = me->attr[i];

		if (mask & OMCI_ATTR_BIT(i + 1)) {
			memcpy(next + size, in + pos, width);
			pos += width;
		}
		size += width;
	}
	if (!memcmp(row, next, size))
		return OMCI_RC_OK;

	switch (cls) {
	case OMCI_ME_HUAWEI_DESCRIPTION:
		if (next[0] > OMCI_HUAWEI_PARTS)
			goto reject;
		break;
	case OMCI_ME_HUAWEI_ABILITY: {
		bool date_changed = memcmp(next + HUAWEI_DATE_OFFSET, row + HUAWEI_DATE_OFFSET, 6);
		bool qos_changed = huawei_qos_enabled(state->uni_qos) &&
			memcmp(next + HUAWEI_MAPPING_OFFSET + 3, row + HUAWEI_MAPPING_OFFSET + 3, 3);

		if (date_changed && !huawei_clock_update(next, &update))
			goto reject;
		if (qos_changed)
			huawei_qos_update(state->uni_qos, next, state->ds_weights, &update);
		break;
	}
	case OMCI_ME_HUAWEI_UNI_QOS:
		if (huawei_qos_enabled(next) != huawei_qos_enabled(row))
			huawei_qos_update(next, state->ability, state->ds_weights, &update);
		break;
	}
	if ((update.set_date || update.set_qos) &&
	    (!apply || !apply->update || !apply->update(apply->context, &update)))
		goto reject;
	memcpy(row, next, size);
	return OMCI_RC_OK;
reject:
	*failed = mask & known;
	return OMCI_RC_ATTR_FAILED;
}

unsigned int omci_huawei_upload_masks(u16 cls, u16 masks[16])
{
	const struct huawei_me *me = huawei_find(cls);
	unsigned int i, count = 0, size = 0;
	u16 mask = 0;

	if (!me)
		return 0;
	for (i = 0; i < HUAWEI_ATTRS && me->attr[i]; i++) {
		u8 width = me->attr[i];

		if (size + width > HUAWEI_UPLOAD_BYTES) {
			masks[count++] = mask;
			mask = 0;
			size = 0;
		}
		mask |= OMCI_ATTR_BIT(i + 1);
		size += width;
	}
	masks[count++] = mask;
	return count;
}
