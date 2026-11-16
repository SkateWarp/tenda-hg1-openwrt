/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GPON_OMCI_POLICY_H
#define GPON_OMCI_POLICY_H

#include "gpon_omci_service.h"
#include "gpon_omci_packet.h"

#define OMCI_POLICY_ROUTES 64
#define OMCI_POLICY_MAPPERS 16
#define OMCI_POLICY_FILTERS 16
#define OMCI_POLICY_LEGACY_PROGRAMS 16
#define OMCI_POLICY_ABSENT 0xff
#define OMCI_POLICY_TAG_CONFLICT 1
#define OMCI_POLICY_MAC_FILTER 2
#define OMCI_POLICY_PREASSIGN 4
#define OMCI_POLICY_FDB_REQUIRED 8

struct omci_policy_mapper {
	u16 inst;
	u16 iw[8];
	u8 dscp[24], unmarked, default_pbit;
};
struct omci_policy_filter {
	u16 inst;
	struct gpon_vlan_admit filter;
};
struct omci_policy_route {
	struct omci_service_route path;
	u8 program[OMCI_SERVICE_STAGE_N];
	u8 legacy[OMCI_SERVICE_STAGE_N], legacy_mask;
	u8 mapper, filter[2], blocked; /* filter[0] UNI, filter[1] ANI */
};

/* Build this in private storage under the MIB exclusion, then publish the
 * complete immutable object. Not a stack object on small MIPS kernels.
 * Hardware flow numbers and lifetime ownership remain the adapter's job. */
struct omci_service_policy {
	struct omci_service_graph_stats graph;
	struct omci_policy_route route[OMCI_POLICY_ROUTES];
	struct gpon_vlan_program program[GPON_EXT_VLAN_MAX];
	struct gpon_legacy_vlan_program legacy[OMCI_POLICY_LEGACY_PROGRAMS];
	struct omci_policy_mapper mapper[OMCI_POLICY_MAPPERS];
	struct omci_policy_filter filter[OMCI_POLICY_FILTERS];
	u8 routes, programs, mappers, filters, legacy_programs;
	bool ready;
};

int omci_service_policy_build(struct omci_onu *onu, struct omci_service_policy *policy);

enum omci_policy_result {
	OMCI_POLICY_FORWARD,
	OMCI_POLICY_DISCARD,
	OMCI_POLICY_AMBIGUOUS,
	OMCI_POLICY_INVALID,
};

/* UNI identity is mandatory and typed. RX also supplies the GEM recovered
 * from its currently installed hardware flow, never inferred from VLAN ID.
 * A successful choice only expresses MIB policy, not hardware readiness. */
struct omci_policy_query {
	u16 uni_class, uni_inst, gem;
	bool downstream;
};
struct omci_policy_choice {
	struct gpon_vlan_packet packet;
	u8 route;
};

/* A physical ONU can expose one Ethernet UNI and one VEIP side by side.
 * A missing endpoint has present=false, independent of the instance ID. */
struct omci_wire_endpoints {
	u16 ethernet, veip;
	bool ethernet_present, veip_present;
};
bool omci_wire_contains(const struct omci_wire_endpoints *endpoints,
			const struct omci_service_route *route);

enum gpon_packet_result omci_policy_route_run(const struct omci_service_policy *policy,
					     unsigned int route, bool downstream,
					     struct gpon_vlan_packet *packet);
enum omci_policy_result omci_policy_select(const struct omci_service_policy *policy,
					   const struct omci_policy_query *query,
					   const struct gpon_vlan_packet *packet,
					   struct omci_policy_choice *choice);
enum omci_policy_result omci_policy_select_wire(const struct omci_service_policy *policy,
						const struct omci_wire_endpoints *endpoints,
						bool downstream, u16 gem,
						const struct gpon_vlan_packet *packet,
						struct omci_policy_choice *choice);

#endif
