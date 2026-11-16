/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <linux/errno.h>
#include <linux/string.h>
#include "gpon_omci_runtime.h"

static bool runtime_advance(struct omci_policy_runtime *r)
{
	if (r->generation == ~(u64)0) {
		memset(r->installed, 0, sizeof(r->installed));
		return false;
	}
	r->generation++;
	return true;
}

void omci_runtime_withdraw(struct omci_policy_runtime *r)
{
	unsigned int i;
	bool changed = false;

	for (i = 0; i < OMCI_POLICY_ROUTES; i++) {
		changed |= r->installed[i] != 0;
		r->installed[i] = 0;
	}
	if (changed)
		runtime_advance(r);
}

void omci_runtime_withdraw_flow(struct omci_policy_runtime *r, u8 flow)
{
	unsigned int i;
	bool changed = false;

	for (i = 0; i < OMCI_POLICY_ROUTES; i++)
		if (r->flow[i] == flow && r->installed[i]) {
			r->installed[i] = 0;
			changed = true;
		}
	if (changed)
		runtime_advance(r);
}

bool omci_runtime_active(const struct omci_policy_runtime *r)
{
	unsigned int i;

	if (!r->policy.ready)
		return false;
	for (i = 0; i < r->policy.routes && i < OMCI_POLICY_ROUTES; i++)
		if (r->installed[i])
			return true;
	return false;
}

static int runtime_publish(struct omci_policy_runtime *r, const struct omci_service_policy *p,
			  const struct omci_runtime_owner *owners, unsigned int count,
			  u16 uni_class, u16 uni_inst, const struct omci_wire_endpoints *wire)
{
	u8 installed[OMCI_POLICY_ROUTES] = { 0 }, flow[OMCI_POLICY_ROUTES] = { 0 };
	unsigned int i, j;
	bool endpoint = false;

	if (!p || !p->ready || p->routes > OMCI_POLICY_ROUTES ||
	    count > 128 || (count && !owners) ||
	    (wire ? !wire->ethernet_present && !wire->veip_present :
		    uni_class != 11 && uni_class != 329)) {
		omci_runtime_withdraw(r);
		return -EINVAL;
	}
	for (i = 0; i < p->routes; i++) {
		const struct omci_policy_route *route = &p->route[i];
		const struct omci_service_route *path = &route->path;
		bool found = false, conflict = false;

		if (wire ? !omci_wire_contains(wire, path) :
		    path->uni_class != uni_class || path->uni_inst != uni_inst)
			continue;
		endpoint = true;
		if ((route->blocked && !wire) || (path->flags & OMCI_SERVICE_LOCKED))
			continue;
		for (j = 0; j < count; j++) {
			const struct omci_runtime_owner *o = &owners[j];
			u8 directions = o->directions & path->direction;

			if (o->gem != path->gem_port || o->gem > 4095 || o->flow >= 128 ||
			    !o->directions || (o->directions & ~3))
				continue;
			if (!(path->flags & OMCI_SERVICE_ALLOC_KNOWN) || o->alloc > 4095 ||
			    o->alloc != path->alloc_id || route->blocked)
				directions &= ~1u;
			if (!directions)
				continue;
			if (found && flow[i] != o->flow)
				conflict = true;
			flow[i] = o->flow;
			installed[i] |= directions;
			found = true;
		}
		if (conflict)
			installed[i] = 0;
	}
	if (!endpoint) {
		omci_runtime_withdraw(r);
		return -ENOENT;
	}
	if (r->wire == !!wire && (!wire || !memcmp(&r->endpoints, wire, sizeof(*wire))) &&
	    r->uni_class == uni_class && r->uni_inst == uni_inst &&
	    !memcmp(&r->policy, p, sizeof(*p)) &&
	    !memcmp(r->installed, installed, sizeof(installed)) &&
	    !memcmp(r->flow, flow, sizeof(flow)))
		return 0;
	if (!runtime_advance(r))
		return -EOVERFLOW;
	r->policy = *p;
	r->uni_class = uni_class;
	r->uni_inst = uni_inst;
	r->wire = !!wire;
	if (wire)
		r->endpoints = *wire;
	memcpy(r->installed, installed, sizeof(installed));
	memcpy(r->flow, flow, sizeof(flow));
	return 0;
}

int omci_runtime_publish(struct omci_policy_runtime *r, const struct omci_service_policy *p,
			 const struct omci_runtime_owner *owners, unsigned int count,
			 u16 uni_class, u16 uni_inst)
{
	return runtime_publish(r, p, owners, count, uni_class, uni_inst, NULL);
}

int omci_runtime_publish_wire(struct omci_policy_runtime *r, const struct omci_service_policy *p,
			      const struct omci_runtime_owner *owners, unsigned int count,
			      const struct omci_wire_endpoints *wire)
{
	return runtime_publish(r, p, owners, count, 0, 0, wire);
}

enum omci_policy_result omci_runtime_prepare(const struct omci_policy_runtime *r,
			 const u8 *frame, unsigned int length, bool downstream, u16 gem,
			 struct omci_packet_decision *decision)
{
	struct omci_policy_query query = { r->uni_class, r->uni_inst, gem, downstream };
	struct omci_policy_choice choice;
	struct gpon_vlan_packet packet;
	u16 tpids[2 * GPON_EXT_VLAN_MAX];
	unsigned int i, n = 0;
	enum omci_policy_result result;
	u8 direction = downstream ? 2 : 1;

	if (!decision || !omci_runtime_active(r) || r->policy.programs > GPON_EXT_VLAN_MAX)
		return OMCI_POLICY_INVALID;
	if (!downstream || !r->wire) {
		for (i = 0; i < r->policy.programs; i++) {
			tpids[n++] = r->policy.program[i].input_tpid;
			tpids[n++] = r->policy.program[i].output_tpid;
		}
		if (!gpon_packet_parse(frame, length, tpids, n, &packet))
			return OMCI_POLICY_INVALID;
	}
	/* Evaluate the whole policy before consulting ownership. An unavailable
	 * matching route must not make another GEM win an otherwise ambiguous frame. */
	if (r->wire)
		result = omci_policy_select_wire(&r->policy, &r->endpoints, downstream, gem,
						 downstream ? NULL : &packet, &choice);
	else
		result = omci_policy_select(&r->policy, &query, &packet, &choice);
	if (result != OMCI_POLICY_FORWARD)
		return result;
	if (!(r->installed[choice.route] & direction))
		return OMCI_POLICY_DISCARD;
	decision->packet = choice.packet;
	decision->generation = r->generation;
	decision->route = choice.route;
	decision->flow = r->flow[choice.route];
	decision->direction = direction;
	decision->wire = r->wire;
	return OMCI_POLICY_FORWARD;
}

bool omci_runtime_validate(const struct omci_policy_runtime *r,
			   const struct omci_packet_decision *d)
{
	return d && r->policy.ready && d->generation == r->generation && d->wire == r->wire &&
		d->route < r->policy.routes && d->route < OMCI_POLICY_ROUTES &&
		(d->direction == 1 || d->direction == 2) &&
		(r->installed[d->route] & d->direction) && r->flow[d->route] == d->flow;
}
