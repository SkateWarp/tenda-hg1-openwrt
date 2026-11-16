/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GPON_OMCI_RUNTIME_H
#define GPON_OMCI_RUNTIME_H

#include "gpon_omci_policy.h"

/* The adapter supplies only confirmed hardware owners. A downstream owner
 * needs no allocation; an upstream owner always carries a known Alloc-ID.
 * Flow numbers are internal NIC identifiers, not wire GEM Port-IDs. */
struct omci_runtime_owner {
	u16 gem, alloc;
	u8 flow, directions;
};

/* All access is serialized by the adapter. There are no kernel pointers or
 * allocations here. Withdraw before touching a published hardware owner;
 * the adapter then waits for its DMA and hardware retirement obligations.
 * A generation detects software replacement, not the age of a hardware RX. */
struct omci_policy_runtime {
	struct omci_service_policy policy;
	u64 generation;
	u16 uni_class, uni_inst;
	struct omci_wire_endpoints endpoints;
	bool wire;
	u8 installed[OMCI_POLICY_ROUTES], flow[OMCI_POLICY_ROUTES];
};

struct omci_packet_decision {
	struct gpon_vlan_packet packet;
	u64 generation;
	u8 route, flow, direction;
	bool wire;
};

void omci_runtime_withdraw(struct omci_policy_runtime *runtime);
void omci_runtime_withdraw_flow(struct omci_policy_runtime *runtime, u8 flow);
/* The explicit endpoint must exist in the complete candidate. Publication
 * accepts missing owners, but never calls those routes installed. Conflicting
 * owners leave the affected route unavailable in both directions. */
int omci_runtime_publish(struct omci_policy_runtime *runtime,
			 const struct omci_service_policy *policy,
			 const struct omci_runtime_owner *owners, unsigned int count,
			 u16 uni_class, u16 uni_inst);
int omci_runtime_publish_wire(struct omci_policy_runtime *runtime,
			      const struct omci_service_policy *policy,
			      const struct omci_runtime_owner *owners, unsigned int count,
			      const struct omci_wire_endpoints *endpoints);
bool omci_runtime_active(const struct omci_policy_runtime *runtime);
enum omci_policy_result omci_runtime_prepare(const struct omci_policy_runtime *runtime,
			 const u8 *frame, unsigned int length, bool downstream, u16 gem,
			 struct omci_packet_decision *decision);
bool omci_runtime_validate(const struct omci_policy_runtime *runtime,
			   const struct omci_packet_decision *decision);

#endif
