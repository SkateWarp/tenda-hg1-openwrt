/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef TENDA_HG1_GPON_PROFILE_H
#define TENDA_HG1_GPON_PROFILE_H

#include <linux/types.h>

/* The receiver portion of the pinned HG1 V26 constructor. Register offsets
 * are relative to GPON_PHYS_BASE (SWCORE + 0x700000), as gpon_rd/gpon_wr use.
 * This is immutable planning data, not an executor or an authorization gate.
 *
 * Caller prerequisites: HG1 identity, completed mode/reset and inventory,
 * upstream producer closure, optical inhibit, serialized initialization and
 * no concurrent receiver writers. Preserve unrelated masked bits and check
 * each owned-field readback. Failure stays inhibited; do not replay the plan.
 *
 * V21/V22 userspace profiles agree with V26, but their cold kernel sequence
 * has not been instruction-traced here. This recipe is specifically V26
 * evidence and must not be presented as a universal RTL9602C board profile.
 *
 * Complete stock configuration interleaves upstream work at the phase
 * boundaries below. The receiver-only projection deliberately excludes laser
 * timing, protected upstream settings, AES, automatic PLOAM banks, GPIO,
 * identity and OMCI inventory. It cannot establish complete cold-start parity.
 * Provenance and host oracle: tools/tenda-hg1/GPON-PROFILE.md.
 */
struct tenda_hg1_gpon_rx_field {
	u32 reg;
	u32 mask;
	u32 value;
};

enum tenda_hg1_gpon_rx_boundary {
	HG1_GPON_RX_START = 0,
	HG1_GPON_RX_BEFORE_LASER_TIMING = 1,
	HG1_GPON_RX_BEFORE_UPSTREAM_CONFIG = 14,
	HG1_GPON_RX_BEFORE_RDI_FORCE_LASER = 23,
	HG1_GPON_RX_BEFORE_UPSTREAM_CRC = 24,
	HG1_GPON_RX_COUNT = 24,
};

static const struct tenda_hg1_gpon_rx_field tenda_hg1_gpon_rx_fields[] = {
	{ 0x1040, 0x0000001f, 0x00000003 }, /* LOS low five bits */
	{ 0x1014, 0x00000001, 0x00000000 }, /* DS scrambling */
	{ 0x1014, 0x00000010, 0x00000000 }, /* DS FEC bypass */
	{ 0x1014, 0x0000000e, 0x00000000 }, /* DS FEC threshold */
	{ 0x101c, 0x00000100, 0x00000100 }, /* PLOAM ONU filter */
	{ 0x101c, 0x00000200, 0x00000200 }, /* PLOAM broadcast */
	{ 0x101c, 0x00000400, 0x00000400 }, /* PLOAM CRC */
	{ 0x1014, 0x00000200, 0x00000200 }, /* BWmap CRC */
	{ 0x1014, 0x00000400, 0x00000400 }, /* BWmap ONU filter */
	{ 0x1014, 0x00000100, 0x00000000 }, /* PLEND */
	{ 0x4098, 0x0000001f, 0x00000010 }, /* GEM timeout */
	{ 0x4080, 0x00000008, 0x00000008 }, /* GEM FCS */
	{ 0x1208, 0xffffffff, 0x00000011 }, /* Ethernet PTI, whole word */
	{ 0x1204, 0xffffffff, 0x00000011 }, /* OMCI PTI, whole word */
	{ 0x4080, 0x00000040, 0x00000040 }, /* Broadcast pass */
	{ 0x4080, 0x00000010, 0x00000010 }, /* Non-multicast pass */
	{ 0x409c, 0x00ffffff, 0x0001005e }, /* IPv4 multicast pattern */
	{ 0x40a0, 0x0000ffff, 0x00003333 }, /* IPv6 multicast pattern */
	{ 0x4080, 0x00000001, 0x00000001 }, /* MAC filter */
	{ 0x4080, 0x00000002, 0x00000000 },
	{ 0x4080, 0x00000004, 0x00000000 },
	{ 0x4080, 0x00000200, 0x00000000 },
	{ 0x4080, 0x00000400, 0x00000000 },
	{ 0x1014, 0x000000c0, 0x00000000 }, /* Initial serial repetitions */
};

#endif
