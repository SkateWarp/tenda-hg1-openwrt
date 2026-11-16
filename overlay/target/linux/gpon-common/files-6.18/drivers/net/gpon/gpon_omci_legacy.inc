/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ME 78 association resolution, included in the MIB compiler. G.988 9.3.12
 * assigns different codes from ME 171, notably 2/3 and 10/11. Resolve each
 * against the typed path before copying any operation into its snapshot. */
static int omci_policy_legacy_stage(const struct omci_me_inst *e,
				    const struct omci_service_route *r)
{
	u16 target = e->body[4] ? omci_graph_u16(e->body + 5) : e->inst;

	switch (e->body[4]) {
	case 0:
	case 10:
		if (r->uni_class == OMCI_ME_PPTP_ETH_UNI && r->uni_inst == target)
			return OMCI_SERVICE_UNI;
		break;
	case 11:
		if (r->uni_class == OMCI_ME_VEIP && r->uni_inst == target)
			return OMCI_SERVICE_UNI;
		break;
	case 2:
		if ((r->flags & OMCI_SERVICE_MAPPED) && r->mapper == target)
			return OMCI_SERVICE_MAPPER;
		break;
	case 3:
		if (!(r->flags & OMCI_SERVICE_BRIDGED))
			break;
		if (r->uni_bridge_port == target)
			return OMCI_SERVICE_UNI_BRIDGE;
		if (r->ani_bridge_port == target)
			return OMCI_SERVICE_ANI_BRIDGE;
		break;
	case 5:
	case 6:
		if (r->iw_class == (e->body[4] == 5 ? OMCI_ME_GEM_IW_TP : OMCI_ME_MCAST_GEM_IW_TP) &&
		    r->iw_inst == target)
			return OMCI_SERVICE_IW;
		break;
	}
	return -1;
}

static int omci_policy_legacy_copy(struct omci_policy_build *b, const struct omci_me_inst *e)
{
	struct omci_service_policy *p = b->policy;
	struct gpon_legacy_vlan_program *v;
	unsigned int i;

	for (i = 0; i < p->legacy_programs; i++)
		if (p->legacy[i].inst == e->inst)
			return i;
	if (p->legacy_programs == OMCI_POLICY_LEGACY_PROGRAMS)
		return -ENOSPC;
	v = &p->legacy[p->legacy_programs];
	v->inst = e->inst;
	v->upstream_mode = e->body[0];
	v->tci = omci_graph_u16(e->body + 1);
	v->downstream_mode = e->body[3];
	if (!gpon_legacy_vlan_program_valid(v))
		return -EOPNOTSUPP;
	return p->legacy_programs++;
}

static int omci_policy_legacy_collect(struct omci_policy_build *b, struct omci_policy_route *r)
{
	unsigned int i;
	int stage, index;

	for (i = 0; i < OMCI_STORE_MAX; i++) {
		const struct omci_me_inst *e = &b->onu->store[i];

		if (!e->used || e->class_id != OMCI_ME_VLAN_TAG_OP)
			continue;
		if (e->blen != 7)
			return -EINVAL;
		stage = omci_policy_legacy_stage(e, &r->path);
		if (stage < 0)
			continue;
		/* An implicit PPTP/IP-host identifier collision has no unique
		 * interpretation. Explicit pointers avoid this legacy ambiguity. */
		if (!e->body[4] && (omci_inst_exists(b->onu, OMCI_ME_IP_HOST, e->inst) ||
				    omci_inst_exists(b->onu, OMCI_ME_IPV6_HOST, e->inst)))
			r->blocked |= OMCI_POLICY_TAG_CONFLICT;
		index = omci_policy_legacy_copy(b, e);
		if (index < 0)
			return index;
		/* Do not invent an order for duplicate legacy operations, or a
		 * legacy and extended operation attached at the same position. */
		if ((r->legacy_mask & (1u << stage)) || r->program[stage] != OMCI_POLICY_ABSENT)
			r->blocked |= OMCI_POLICY_TAG_CONFLICT;
		r->legacy_mask |= 1u << stage;
		r->legacy[stage] = index;
	}
	return 0;
}
