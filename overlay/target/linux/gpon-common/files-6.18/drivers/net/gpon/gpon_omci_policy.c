/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <linux/string.h>
#include "gpon_omci_policy.h"

static enum gpon_packet_result policy_stage(const struct omci_service_policy *p,
					   const struct omci_policy_route *r,
					   unsigned int stage, bool downstream,
					   struct gpon_vlan_packet *packet)
{
	u8 index = r->program[stage];

	if (r->legacy_mask & (1u << stage)) {
		u8 legacy = r->legacy[stage];

		if (index != OMCI_POLICY_ABSENT || legacy >= p->legacy_programs ||
		    legacy >= OMCI_POLICY_LEGACY_PROGRAMS)
			return GPON_PACKET_INVALID;
		return gpon_legacy_vlan_program_run(&p->legacy[legacy], downstream, packet);
	}
	if (index == OMCI_POLICY_ABSENT)
		return GPON_PACKET_FORWARD;
	if (index >= p->programs || index >= GPON_EXT_VLAN_MAX)
		return GPON_PACKET_INVALID;
	return gpon_vlan_program_run(&p->program[index], downstream, packet);
}

static enum gpon_packet_result policy_filter(const struct omci_service_policy *p,
					    const struct omci_policy_route *r,
					    unsigned int side, bool egress,
					    const struct gpon_vlan_packet *packet)
{
	u8 index = r->filter[side];

	if (index == OMCI_POLICY_ABSENT)
		return GPON_PACKET_FORWARD;
	if (index >= p->filters || index >= OMCI_POLICY_FILTERS)
		return GPON_PACKET_INVALID;
	return gpon_vlan_admit_packet(&p->filter[index].filter, packet, egress, false);
}

enum gpon_packet_result omci_policy_route_run(const struct omci_service_policy *p,
					     unsigned int index, bool downstream,
					     struct gpon_vlan_packet *packet)
{
	const struct omci_policy_route *r;
	struct gpon_vlan_packet candidate;
	enum gpon_packet_result rc;
	unsigned int step;

	if (!p || !p->ready || !packet || index >= p->routes || index >= OMCI_POLICY_ROUTES)
		return GPON_PACKET_INVALID;
	r = &p->route[index];
	if (r->blocked || (r->path.flags & OMCI_SERVICE_LOCKED) ||
	    !(r->path.direction & (downstream ? 2 : 1)))
		return GPON_PACKET_DISCARD;
	candidate = *packet;
	for (step = 0; step < OMCI_SERVICE_STAGE_N; step++) {
		unsigned int stage = downstream ? OMCI_SERVICE_STAGE_N - 1 - step : step;

		/* Tag filters are closer to the bridge than its tag operations,
		 * G.988 Figure 9.3.11-1. They see the intermediate frame. */
		if (stage == (downstream ? OMCI_SERVICE_UNI_BRIDGE : OMCI_SERVICE_ANI_BRIDGE)) {
			rc = policy_filter(p, r, downstream ? 1 : 0, false, &candidate);
			if (rc != GPON_PACKET_FORWARD)
				return rc;
			rc = policy_filter(p, r, downstream ? 0 : 1, true, &candidate);
			if (rc != GPON_PACKET_FORWARD)
				return rc;
		}
		rc = policy_stage(p, r, stage, downstream, &candidate);
		if (rc != GPON_PACKET_FORWARD)
			return rc;
		if (!downstream && stage == OMCI_SERVICE_MAPPER && r->mapper != OMCI_POLICY_ABSENT) {
			const struct omci_policy_mapper *m;
			u8 pri;

			if (r->mapper >= p->mappers || r->mapper >= OMCI_POLICY_MAPPERS)
				return GPON_PACKET_INVALID;
			m = &p->mapper[r->mapper];
			pri = gpon_packet_priority(&candidate, m->dscp, m->unmarked, m->default_pbit);
			if (pri > 7 || m->iw[pri] == 0xffff || m->iw[pri] != r->path.iw_inst)
				return GPON_PACKET_DISCARD;
		}
	}
	*packet = candidate;
	return GPON_PACKET_FORWARD;
}

enum omci_policy_result omci_policy_select(const struct omci_service_policy *p,
					   const struct omci_policy_query *q,
					   const struct gpon_vlan_packet *packet,
					   struct omci_policy_choice *choice)
{
	struct omci_policy_choice candidate;
	bool selected = false;
	unsigned int i;

	if (!p || !p->ready || !q || !packet || !choice || p->routes > OMCI_POLICY_ROUTES ||
	    (q->uni_class != 11 && q->uni_class != 329))
		return OMCI_POLICY_INVALID;
	for (i = 0; i < p->routes; i++) {
		const struct omci_service_route *r = &p->route[i].path;
		struct gpon_vlan_packet tested = *packet;
		enum gpon_packet_result result;

		if (r->uni_class != q->uni_class || r->uni_inst != q->uni_inst ||
		    (q->downstream && r->gem_port != q->gem))
			continue;
		result = omci_policy_route_run(p, i, q->downstream, &tested);
		if (result == GPON_PACKET_INVALID)
			return OMCI_POLICY_INVALID;
		if (result != GPON_PACKET_FORWARD)
			continue;
		if (selected) {
			const struct omci_service_route *prev = &p->route[candidate.route].path;

			/* Two typed CTPs can share a wire GEM. Deduplicate only when
			 * both the resource and resulting Ethernet frame agree. */
			if (prev->gem_port != r->gem_port ||
			    (!q->downstream && (prev->alloc_id != r->alloc_id ||
			     ((prev->flags ^ r->flags) & OMCI_SERVICE_ALLOC_KNOWN))) ||
			    tested.tags != candidate.packet.tags ||
			    memcmp(tested.tag, candidate.packet.tag, sizeof(tested.tag)))
				return OMCI_POLICY_AMBIGUOUS;
		} else {
			candidate.packet = tested;
			candidate.route = i;
			selected = true;
		}
	}
	if (!selected)
		return OMCI_POLICY_DISCARD;
	*choice = candidate;
	return OMCI_POLICY_FORWARD;
}
