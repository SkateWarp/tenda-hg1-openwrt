/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <linux/errno.h>

#include "gpon_omci_huawei.h"
#include "hwio.h"
#include "rtl9602c_uni_qos.h"

#define RTL9602C_QOS_PRI_TO_QUEUE	0x1c0b0
#define RTL9602C_QOS_PORT_MAP_GROUP	0x1c0c0
#define RTL9602C_QOS_QUEUE_TYPES		0x2d85c
#define RTL9602C_QOS_WEIGHT_ZERO		0x2d824
#define RTL9602C_QOS_WEIGHTS		0x2d82c
#define RTL9602C_QOS_GROUPS		4
#define RTL9602C_QOS_PORTS		4
#define RTL9602C_QOS_COPPER_PORTS	2
#define RTL9602C_QOS_MAP_MASK		0xffffffu
#define RTL9602C_QOS_TYPES_MASK		0xffu

struct qos_change {
	u32 offset;
	u32 mask;
	u32 desired;
	u32 previous;
};

static void qos_write(const struct hwio *io, const struct qos_change *field, u32 value)
{
	u32 old = hwio_rd(io, field->offset);
	u32 next = (old & ~field->mask) | (value & field->mask);

	if (old != next)
		hwio_wr(io, field->offset, next);
}

static bool qos_check(const struct hwio *io, const struct qos_change *field, u32 value)
{
	return (hwio_rd(io, field->offset) & field->mask) == (value & field->mask);
}

static int qos_commit(const struct hwio *io, struct qos_change *changes, unsigned int count)
{
	unsigned int i;
	bool restored = true;

	for (i = 0; i < count; i++) {
		changes[i].previous = hwio_rd(io, changes[i].offset);
		qos_write(io, &changes[i], changes[i].desired);
		if (!qos_check(io, &changes[i], changes[i].desired))
			goto rollback;
	}
	return 0;

rollback:
	for (i++; i > 0; i--) {
		struct qos_change *field = &changes[i - 1];

		qos_write(io, field, field->previous);
		restored &= qos_check(io, field, field->previous);
	}
	return restored ? -EIO : -EUCLEAN;
}

static unsigned int qos_group(u32 selectors, unsigned int port)
{
	return (selectors >> (2 * port)) & 3;
}

static unsigned int qos_other_groups(u32 selectors, unsigned int port)
{
	unsigned int used = 0;
	unsigned int i;

	for (i = 0; i < RTL9602C_QOS_PORTS; i++)
		if (i != port)
			used |= 1u << qos_group(selectors, i);
	return used;
}

int rtl9602c_uni_qos_apply(struct rtl9602c_uni_qos *owner, const struct hwio *io,
			  unsigned int port, const struct omci_huawei_qos *request)
{
	struct rtl9602c_uni_qos next = *owner;
	u32 shift = (port & 1) * 16;
	struct qos_change weights[] = {
		{ .offset = RTL9602C_QOS_WEIGHT_ZERO + 4 * (port / 2), .mask = 0xffffu << shift },
		{ .offset = RTL9602C_QOS_WEIGHTS + 12 * port, .mask = 0x3fffffffu },
		{ .offset = RTL9602C_QOS_WEIGHTS + 12 * port + 4, .mask = 0x3fffffffu },
		{ .offset = RTL9602C_QOS_WEIGHTS + 12 * port + 8, .mask = 0x3ffu },
	};
	struct qos_change changes[8];
	u32 selectors, group, used, type_offset, previous_types, types, map = 0;
	unsigned int i, n = 0;
	bool override = request->enabled && request->map_override;
	int ret;

	if (!io || !io->rd || !io->wr || port >= RTL9602C_QOS_COPPER_PORTS)
		return -EINVAL;
	if (owner->rollback_failed)
		return -EUCLEAN;
	if (!owner->active && !request->enabled)
		return 0;
	if (owner->active && owner->port != port)
		return -EINVAL;
	selectors = hwio_rd(io, RTL9602C_QOS_PORT_MAP_GROUP);
	group = qos_group(selectors, port);
	used = qos_other_groups(selectors, port);
	type_offset = RTL9602C_QOS_QUEUE_TYPES + 4 * port;
	previous_types = hwio_rd(io, type_offset) & RTL9602C_QOS_TYPES_MASK;

	for (i = 0; i < 4; i++)
		weights[i].desired = hwio_rd(io, weights[i].offset) & weights[i].mask;

	if (!owner->active) {
		next.port = port;
		next.original_group = group;
		next.override_group = RTL9602C_QOS_GROUPS;
		next.original_types = previous_types;
		for (i = 0; i < 4; i++)
			next.original_weights[i] = weights[i].desired;
	}
	if (group != (next.override_group < RTL9602C_QOS_GROUPS ?
		      next.override_group : next.original_group))
		return -EIO;
	if (next.override_group < RTL9602C_QOS_GROUPS &&
	    (used & (1u << next.override_group)))
		return -EBUSY;

	if (request->enabled) {
		types = 0;
		for (i = 0; i < 8; i++) {
			unsigned int word = i ? 1 + (i - 1) / 3 : 0;
			unsigned int bit = i ? 10 * ((i - 1) % 3) : shift;
			u32 mask = (i ? 0x3ffu : 0xffffu) << bit;

			if (override) {
				if (request->queue[i] > 7)
					return -EINVAL;
				map |= (u32)request->queue[i] << (3 * i);
			}
			if (!request->weight[i])
				continue;
			types |= 1u << i;
			weights[word].desired = (weights[word].desired & ~mask) |
						((u32)request->weight[i] << bit);
		}
	} else {
		types = next.original_types;
		for (i = 0; i < 4; i++)
			weights[i].desired = next.original_weights[i];
	}
	/* Disable strict queues before updating weights, and enable weighted
	 * queues only after the new weights have been written.
	 */
	changes[n++] = (struct qos_change){
		.offset = type_offset, .mask = RTL9602C_QOS_TYPES_MASK,
		.desired = previous_types & types,
	};
	for (i = 0; i < 4; i++)
		changes[n++] = weights[i];
	changes[n++] = (struct qos_change){
		.offset = type_offset, .mask = RTL9602C_QOS_TYPES_MASK, .desired = types,
	};

	if (override) {
		if (next.override_group == RTL9602C_QOS_GROUPS) {
			/* Use an unselected group so the other ports keep their maps. */
			for (i = 0; i < RTL9602C_QOS_GROUPS; i++)
				if (i != next.original_group && !(used & (1u << i)))
					break;
			/* With one distinct group per port, the old group belongs
			 * to this port alone and can be updated in place.
			 */
			if (i == RTL9602C_QOS_GROUPS) {
				if (used & (1u << next.original_group))
					return -ENOSPC;
				i = next.original_group;
			}
			next.override_group = i;
			next.original_map = hwio_rd(io, RTL9602C_QOS_PRI_TO_QUEUE + 4 * i);
		}
		changes[n++] = (struct qos_change){
			.offset = RTL9602C_QOS_PRI_TO_QUEUE + 4 * next.override_group,
			.mask = RTL9602C_QOS_MAP_MASK, .desired = map,
		};
		changes[n++] = (struct qos_change){
			.offset = RTL9602C_QOS_PORT_MAP_GROUP, .mask = 3u << (2 * port),
			.desired = (u32)next.override_group << (2 * port),
		};
	} else if (next.override_group < RTL9602C_QOS_GROUPS) {
		changes[n++] = (struct qos_change){
			.offset = RTL9602C_QOS_PORT_MAP_GROUP, .mask = 3u << (2 * port),
			.desired = (u32)next.original_group << (2 * port),
		};
		changes[n++] = (struct qos_change){
			.offset = RTL9602C_QOS_PRI_TO_QUEUE + 4 * next.override_group,
			.mask = RTL9602C_QOS_MAP_MASK, .desired = next.original_map,
		};
		next.override_group = RTL9602C_QOS_GROUPS;
	}

	ret = qos_commit(io, changes, n);
	if (ret == -EUCLEAN)
		owner->rollback_failed = true;
	if (!ret) {
		next.active = request->enabled;
		*owner = next;
	}
	return ret;
}
