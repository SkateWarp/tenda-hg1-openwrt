/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RTL9602C_UNI_QOS_H
#define RTL9602C_UNI_QOS_H

#include <linux/types.h>

struct hwio;
struct omci_huawei_qos;

struct rtl9602c_uni_qos {
	u32 original_weights[4];
	u32 original_map;
	u8 port;
	u8 original_group;
	u8 override_group;
	u8 original_types;
	bool active;
	bool rollback_failed;
};

/* The caller owns the switch registers for this copper port and serializes
 * updates with reset. Reset the owner only after a verified release.
 */
int rtl9602c_uni_qos_apply(struct rtl9602c_uni_qos *owner, const struct hwio *io,
			  unsigned int port, const struct omci_huawei_qos *request);

#endif
