/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GPON_OMCI_MIB_H
#define GPON_OMCI_MIB_H

#include <linux/types.h>

#include "gpon_omci_mib_abi.h"

struct omci_onu;

bool omci_mib_rule_valid(const struct gpon_mib_rule *rule);
bool omci_mib_profile_valid(const struct gpon_mib_profile *profile, size_t bytes);
const struct gpon_mib_rule *omci_mib_rule(const struct omci_onu *o, u16 class_id,
					u16 inst, u8 attr);
bool omci_mib_has_rules(const struct omci_onu *o, u16 class_id, u16 inst);
u8 omci_mib_fill_local(struct omci_onu *o, u16 class_id, u16 inst, u16 mask,
		       u8 *out, unsigned int size, u16 *served, u16 *known);
u8 omci_mib_table_local(struct omci_onu *o, u16 class_id, u16 inst,
			u16 mask, u16 seq, u8 *out);
u16 omci_mib_upload_local(struct omci_onu *o, const struct gpon_mib_profile *profile,
			  u16 seq, u8 *out);
void omci_mib_query(struct omci_onu *o, struct gpon_mib_query *query);

#endif
