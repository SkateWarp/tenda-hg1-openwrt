/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LUNA_RX_BINDING_H
#define LUNA_RX_BINDING_H

#include <linux/types.h>

#define LUNA_RX_BINDING_FLOWS 128

/* A copy of a confirmed downstream CAM association. Observe the publication
 * epoch before reading descriptor ownership, snapshot after the DMA barrier,
 * and validate before delivery. This detects a software association change
 * during receive processing; it does not date a
 * packet still inside hardware or certify DMA/pipeline retirement. */
struct luna_rx_binding {
	u64 version;
	u16 gem;
	u8 flow;
};

u64 luna_gpon_rx_observe(void);
bool luna_gpon_rx_snapshot(unsigned int flow, u64 observed,
			  struct luna_rx_binding *binding);
bool luna_gpon_rx_validate(const struct luna_rx_binding *binding);

#endif
