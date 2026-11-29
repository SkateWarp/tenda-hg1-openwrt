/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GPON_OMCI_MIB_H
#define GPON_OMCI_MIB_H

#include <linux/types.h>

#include "gpon_omci_mib_abi.h"

struct omci_onu;

/* Zero is reserved for a new dump request, including after counter wrap. */
static inline u32 omci_mib_generation_next(u32 generation)
{
	generation++;
	return generation ? generation : 1;
}

bool omci_mib_rule_valid(const struct gpon_mib_rule *rule);
bool omci_mib_profile_valid(const struct gpon_mib_profile *profile, size_t bytes);
const struct gpon_mib_rule *omci_mib_rule(const struct omci_onu *o, u16 class_id,
					u16 inst, u8 attr);
bool omci_mib_has_rules(const struct omci_onu *o, u16 class_id, u16 inst);
u8 omci_mib_fill_local(struct omci_onu *o, u16 class_id, u16 inst, u16 mask,
		       u8 *out, unsigned int size, u16 *served, u16 *known);
u8 omci_mib_table_local(struct omci_onu *o, u16 class_id, u16 inst,
			u16 mask, u16 seq, u8 *out);
void omci_mib_upload_clear(struct omci_onu *o);
bool omci_mib_upload_start(struct omci_onu *o);
bool omci_mib_upload_read(const struct omci_onu *o, u16 seq, u8 *out);
void omci_mib_query(struct omci_onu *o, struct gpon_mib_query *query);

/* Read-only enumeration of the effective MIB: instance and attribute
 * metadata without values (the tool reads scalars through GPON_MIB_QUERY),
 * and the coherent freeze of one table or one opaque native body into
 * caller memory.  The caller holds the controller's serialization, exactly
 * as for omci_mib_query(); both are memory-only and change no model state. */
void omci_mib_dump_meta(struct omci_onu *o, struct gpon_mib_dump *view);
int omci_mib_snapshot_copy(struct omci_onu *o, struct gpon_mib_snapshot *request,
			   u8 *table, u32 capacity);

#endif
