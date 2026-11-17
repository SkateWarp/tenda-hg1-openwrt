/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HG1_DATAPATH_H
#define HG1_DATAPATH_H

/* The current L34 classifier selects the primary SID on upstream egress.
 * There is no verified downstream GEM check before a routed lookup. */
static inline int hg1_l34_ingress_isolated(void)
{
	return 0;
}

/* RTL9602C physical port isolation: two 11-bit fields per 32-bit word.
 * Recovered HG1 V26 register contract; see tools/tenda-hg1/DATAPATH.md.
 * Transparent traffic traverses the CPU bridge so OMCI remains independent.
 * The PON and copper ports may each reach the CPU, never one another by
 * ordinary switch lookup. Bits 10:4 name CPU extension ports. */
static inline unsigned int hg1_isolation_mask(unsigned int port, unsigned int transparent)
{
	if (!transparent && port < 2)
		return 0x7fb; /* both LAN ports, CPU and extensions; never PON */
	return port == 3 ? 0x7ff : 0x7f8 | (1u << port);
}

static inline unsigned int hg1_isolation_word(unsigned int old,
					     unsigned int first_port, unsigned int transparent)
{
	return (old & ~0x003fffffu) | hg1_isolation_mask(first_port, transparent) |
		(hg1_isolation_mask(first_port + 1, transparent) << 11);
}
#endif
