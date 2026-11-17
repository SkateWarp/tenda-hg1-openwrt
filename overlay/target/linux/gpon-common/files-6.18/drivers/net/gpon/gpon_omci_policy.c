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

static bool policy_same_resource(const struct omci_service_route *a,
				 const struct omci_service_route *b, bool downstream)
{
	return a->gem_port == b->gem_port &&
	       (downstream || (a->alloc_id == b->alloc_id &&
			       !((a->flags ^ b->flags) & OMCI_SERVICE_ALLOC_KNOWN)));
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
	    (!q->endpoints.ethernet_present && !q->endpoints.veip_present))
		return OMCI_POLICY_INVALID;
	for (i = 0; i < p->routes; i++) {
		const struct omci_service_route *r = &p->route[i].path;
		struct gpon_vlan_packet tested = *packet;
		enum gpon_packet_result result;

		if (!omci_endpoint_matches(&q->endpoints, r) ||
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
			if (!policy_same_resource(prev, r, q->downstream) ||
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

bool omci_endpoint_matches(const struct omci_service_endpoints *e,
			const struct omci_service_route *r)
{
	return (e->ethernet_present && r->uni_class == 11 && r->uni_inst == e->ethernet) ||
	       (e->veip_present && r->uni_class == 329 && r->uni_inst == e->veip);
}

static enum gpon_packet_result policy_inverse_stage(const struct omci_service_policy *p,
						    const struct omci_policy_route *r,
						    unsigned int stage,
						    struct gpon_vlan_packet *packet)
{
	u8 index = r->program[stage];

	if (r->legacy_mask & (1u << stage)) {
		const struct gpon_legacy_vlan_program *legacy;
		u8 id = r->legacy[stage];

		if (index != OMCI_POLICY_ABSENT || id >= p->legacy_programs ||
		    id >= OMCI_POLICY_LEGACY_PROGRAMS)
			return GPON_PACKET_INVALID;
		legacy = &p->legacy[id];
		if (!gpon_legacy_vlan_program_valid(legacy))
			return GPON_PACKET_INVALID;
		if (!legacy->upstream_mode)
			return GPON_PACKET_FORWARD;
		if (!packet->tags || packet->tag[0].tci != legacy->tci)
			return GPON_PACKET_DISCARD;
		if (packet->tag[0].tpid == 0x8100 &&
		    (legacy->upstream_mode == 2 || packet->tags == 1)) {
			packet->tags--;
			memmove(packet->tag, packet->tag + 1, packet->tags * sizeof(packet->tag[0]));
			memset(&packet->tag[packet->tags], 0, sizeof(packet->tag[0]));
		}
		return GPON_PACKET_FORWARD;
	}
	if (index == OMCI_POLICY_ABSENT)
		return GPON_PACKET_FORWARD;
	if (index >= p->programs || index >= GPON_EXT_VLAN_MAX)
		return GPON_PACKET_INVALID;
	return gpon_vlan_program_inverse(&p->program[index], packet);
}

static bool policy_same_tags(const struct gpon_vlan_packet *a, const struct gpon_vlan_packet *b)
{
	return a->tags == b->tags && !memcmp(a->tag, b->tag, a->tags * sizeof(a->tag[0]));
}

static enum gpon_packet_result policy_wire_tx(const struct omci_service_policy *p,
					      unsigned int index,
					      const struct gpon_vlan_packet *wire)
{
	const struct omci_policy_route *r = &p->route[index];
	struct gpon_vlan_packet probe = *wire;
	enum gpon_packet_result rc;
	unsigned int stage;

	/* An input that already yields these wire tags also covers transparent
	 * rules and legacy branches that keep the tag count. */
	rc = omci_policy_route_run(p, index, false, &probe);
	if (rc == GPON_PACKET_INVALID ||
	    (rc == GPON_PACKET_FORWARD && policy_same_tags(&probe, wire)))
		return rc;
	probe = *wire;
	for (stage = OMCI_SERVICE_STAGE_N; stage > 0; stage--) {
		rc = policy_inverse_stage(p, r, stage - 1, &probe);
		if (rc != GPON_PACKET_FORWARD)
			return rc;
	}
	/* Re-run the actual upstream filters, mapper and tag rules. A probe
	 * that cannot reproduce the observed wire shape cannot select a GEM. */
	rc = omci_policy_route_run(p, index, false, &probe);
	if (rc != GPON_PACKET_FORWARD)
		return rc;
	return policy_same_tags(&probe, wire) ? GPON_PACKET_FORWARD : GPON_PACKET_DISCARD;
}

enum omci_policy_result omci_policy_select_wire(const struct omci_service_policy *p,
						const struct omci_service_endpoints *e,
						bool downstream, u16 gem,
						const struct gpon_vlan_packet *packet,
						struct omci_policy_choice *choice)
{
	unsigned int i, selected = OMCI_POLICY_ROUTES;

	if (!p || !p->ready || p->routes > OMCI_POLICY_ROUTES || !e ||
	    (!e->ethernet_present && !e->veip_present) || !choice ||
	    (!downstream && !packet) || (packet && packet->tags > GPON_PACKET_TAGS))
		return OMCI_POLICY_INVALID;
	for (i = 0; i < p->routes; i++) {
		const struct omci_service_route *r = &p->route[i].path;

		if (!omci_endpoint_matches(e, r) || (r->flags & OMCI_SERVICE_LOCKED) ||
		    !(r->direction & (downstream ? 2 : 1)) ||
		    (downstream && gem != r->gem_port))
			continue;
		if (!downstream) {
			enum gpon_packet_result rc;

			if (p->route[i].blocked)
				continue;
			rc = policy_wire_tx(p, i, packet);
			if (rc == GPON_PACKET_INVALID)
				return OMCI_POLICY_INVALID;
			if (rc != GPON_PACKET_FORWARD)
				continue;
		}
		if (selected != OMCI_POLICY_ROUTES) {
			if (!policy_same_resource(&p->route[selected].path, r, downstream))
				return OMCI_POLICY_AMBIGUOUS;
		} else {
			selected = i;
		}
	}
	if (selected == OMCI_POLICY_ROUTES)
		return OMCI_POLICY_DISCARD;
	choice->route = selected;
	if (packet)
		choice->packet = *packet;
	else
		memset(&choice->packet, 0, sizeof(choice->packet));
	return OMCI_POLICY_FORWARD;
}
