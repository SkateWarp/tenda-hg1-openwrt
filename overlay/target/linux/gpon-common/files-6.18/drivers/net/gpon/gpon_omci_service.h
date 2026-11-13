/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GPON_OMCI_SERVICE_H
#define GPON_OMCI_SERVICE_H

#include <linux/types.h>

struct omci_onu;
struct omci_vlan_service;

/* Positions in upstream order. Downstream traverses them in reverse.
 * UNI and ANI bridge filters belong between their corresponding positions;
 * a priority mapper selects its branch on arrival at the mapper position. */
enum omci_service_stage {
	OMCI_SERVICE_UNI,
	OMCI_SERVICE_UNI_BRIDGE,
	OMCI_SERVICE_ANI_BRIDGE,
	OMCI_SERVICE_MAPPER,
	OMCI_SERVICE_IW,
	OMCI_SERVICE_STAGE_N,
};

#define OMCI_SERVICE_BRIDGED	0x01
#define OMCI_SERVICE_MAPPED	0x02
#define OMCI_SERVICE_ALLOC_KNOWN	0x04
#define OMCI_SERVICE_LOCKED	0x08
#define OMCI_SERVICE_MULTICAST	0x10
#define OMCI_SERVICE_BROADCAST	0x20
#define OMCI_SERVICE_GAL_KNOWN	0x40

/* References carry their class through the field or the explicit class ID.
 * Zero is a valid instance/Port-ID/Alloc-ID. Presence is carried by flags,
 * never inferred from a numeric identifier. No pointer into the MIB escapes. */
struct omci_service_route {
	u16 uni_class, uni_inst;
	u16 bridge, uni_bridge_port, ani_bridge_port;
	u16 mapper, iw_class, iw_inst, ctp_inst;
	u16 gem_port, alloc_id, tcont_inst;
	u16 gal_inst, gal_payload;
	u16 evto[OMCI_SERVICE_STAGE_N];
	u8 evto_mask;
	u8 direction;		/* ME 268: upstream=1, downstream=2, both=3 */
	u8 pbit_mask;		/* mapper branches, or all eight without a mapper */
	u8 flags;
};

struct omci_service_graph_stats {
	u16 interworking_points;
	u16 routes;
	u16 unresolved;
	u16 unsupported;
	u16 conflicts;
	u16 locked;
};

typedef int (*omci_service_route_fn)(void *ctx, const struct omci_service_route *route);

/* Caller holds the MIB's write exclusion for the entire walk. The callback
 * may copy routes into a private candidate; a nonzero callback result stops
 * traversal and must prevent publication of that incomplete candidate.
 * This does not install hardware flows or execute VLAN treatment. */
int omci_service_graph_walk(struct omci_onu *onu, omci_service_route_fn emit,
			    void *ctx, struct omci_service_graph_stats *stats);

/* Read the complete fixed priority map, including its 24-byte DSCP scalar.
 * The caller uses the same MIB exclusion as the route walk. */
bool omci_service_mapper(struct omci_onu *onu, u16 inst, u16 iw[8],
			 u8 dscp[24], u8 *unmarked, u8 *default_pbit);

/* Copy resource and meter requests while the same MIB exclusion is held.
 * VLAN-independent: a GEM can be selected by EVTO or priority mapping alone. */
void omci_service_resource(struct omci_onu *onu, const struct omci_service_route *route,
			   struct omci_vlan_service *service);

#endif
