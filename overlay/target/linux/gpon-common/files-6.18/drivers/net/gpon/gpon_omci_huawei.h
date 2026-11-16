/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GPON_OMCI_HUAWEI_H
#define GPON_OMCI_HUAWEI_H

#include <linux/types.h>

#define OMCI_ME_HUAWEI_ABILITY	350
#define OMCI_ME_HUAWEI_UNI_QOS	370
#define OMCI_ME_HUAWEI_DESCRIPTION	373

#define OMCI_HUAWEI_PARTS	15
#define OMCI_HUAWEI_PART_BYTES	25

/* Wire bytes. The Realtek SDK's larger in-memory rows have alignment and
 * string terminators that do not appear on the optical management channel.
 */
struct omci_huawei {
	u8 ability[38];
	u8 uni_qos[10];
	u8 description[1 + OMCI_HUAWEI_PARTS * OMCI_HUAWEI_PART_BYTES];
	u8 ds_weights[8];
};

struct omci_huawei_date {
	u16 year;
	u8 month, day, hour, minute;
};

struct omci_huawei_qos {
	bool enabled, map_override;
	u16 uni;
	u8 queue[8], weight[8];
};

/* The product owns time and switch programming. Requests are serialized by
 * the OMCI caller. A rejected request leaves the managed entity unchanged.
 */
struct omci_huawei_update {
	bool set_date, set_qos;
	struct omci_huawei_date date;
	struct omci_huawei_qos qos;
};

struct omci_huawei_apply {
	void *context;
	bool (*update)(void *context, const struct omci_huawei_update *update);
};

void omci_huawei_reset(struct omci_huawei *state, const u8 *model, size_t len);
bool omci_huawei_class(u16 cls);
bool omci_huawei_instance(u16 cls, u16 inst);
bool omci_huawei_active_qos(const struct omci_huawei *state, struct omci_huawei_qos *qos);
bool omci_huawei_release(const struct omci_huawei *state,
			const struct omci_huawei_apply *apply);
bool omci_huawei_weight_set(struct omci_huawei *state, unsigned int queue, u8 weight,
			  const struct omci_huawei_apply *apply);
u8 omci_huawei_attribute_width(u16 cls, u8 attr);
u8 omci_huawei_get(const struct omci_huawei *state, u16 cls, u16 inst,
		   u16 mask, u8 *out, size_t len, u16 *served, u16 *known);
u8 omci_huawei_set(struct omci_huawei *state, u16 cls, u16 inst, u16 mask,
		   const u8 *in, size_t len, const struct omci_huawei_apply *apply,
		   u16 *unsupported, u16 *failed);
unsigned int omci_huawei_upload_masks(u16 cls, u16 masks[16]);

/* The concrete managed instances, in (class, instance) order: the smallest
 * key strictly after (*cls, *inst), false at the end.  Enumerates the
 * actual huawei_me[] objects; whether a class is managed on this ONU is
 * the caller's existing policy (omci_huawei_managed). */
bool omci_huawei_inst_next(u16 *cls, u16 *inst);

#endif
