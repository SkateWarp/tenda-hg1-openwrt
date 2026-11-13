/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Included by gpon_omci_me.c so the graph uses the same private attribute
 * readers as OMCI Get. G.988 9.2.3/9.2.4/9.3.4/9.3.10/9.3.13/9.5.5.
 * No register access, allocation, packet mutation or hardware ownership. */

struct omci_graph_walk {
	struct omci_onu *onu;
	omci_service_route_fn emit;
	void *ctx;
	struct omci_service_graph_stats *stats;
};

static u16 omci_graph_u16(const u8 *p)
{
	return (u16)p[0] << 8 | p[1];
}

bool omci_service_mapper(struct omci_onu *o, u16 inst, u16 iw[8],
			 u8 dscp[24], u8 *unmarked, u8 *default_pbit)
{
	const struct omci_me_inst *e;
	struct gpon_pbit_map map;
	unsigned int i;

	if (!o || !iw || !dscp || !unmarked || !default_pbit)
		return false;
	e = omci_store_get(o, OMCI_ME_PBIT_MAPPER, inst);
	if (!e || !gpon_pbit_map_decode(e->body, e->blen, &map) ||
	    !omci_attr_read(o, OMCI_ME_PBIT_MAPPER, inst, 11, dscp, 24))
		return false;
	for (i = 0; i < 8; i++)
		iw[i] = map.iw_tp[i];
	*unmarked = map.unmarked_opt;
	*default_pbit = map.default_pbit;
	return true;
}

/* Only an actually declared Ethernet hand-off can terminate a data path. */
static bool omci_graph_uni(struct omci_graph_walk *w, u16 cls, u16 inst,
			   struct omci_service_route *r)
{
	u8 locked;

	if (cls != OMCI_ME_PPTP_ETH_UNI && cls != OMCI_ME_VEIP) {
		w->stats->unsupported++;
		return false;
	}
	if (!omci_inst_exists(w->onu, cls, inst) ||
	    !omci_attr_read(w->onu, cls, inst,
			    cls == OMCI_ME_VEIP ? 1 : 5, &locked, 1)) {
		w->stats->unresolved++;
		return false;
	}
	r->uni_class = cls;
	r->uni_inst = inst;
	if (locked)
		r->flags |= OMCI_SERVICE_LOCKED;
	else
		r->flags &= ~OMCI_SERVICE_LOCKED;
	/* UNI-G has a separate administrative state from the PPTP. */
	if (cls == OMCI_ME_PPTP_ETH_UNI &&
	    omci_inst_exists(w->onu, OMCI_ME_UNI_G, inst) &&
	    omci_attr_read(w->onu, OMCI_ME_UNI_G, inst, 2, &locked, 1) && locked)
		r->flags |= OMCI_SERVICE_LOCKED;
	return true;
}

static int omci_graph_evto_stage(const struct omci_service_route *r, u8 type, u16 ptr)
{
	switch (type) {
	case 0:
		if (!(r->flags & OMCI_SERVICE_BRIDGED))
			break;
		if (ptr == r->uni_bridge_port)
			return OMCI_SERVICE_UNI_BRIDGE;
		if (ptr == r->ani_bridge_port)
			return OMCI_SERVICE_ANI_BRIDGE;
		break;
	case 1:
		if ((r->flags & OMCI_SERVICE_MAPPED) && ptr == r->mapper)
			return OMCI_SERVICE_MAPPER;
		break;
	case 2:
		if (r->uni_class == OMCI_ME_PPTP_ETH_UNI && ptr == r->uni_inst)
			return OMCI_SERVICE_UNI;
		break;
	case 10:
		if (r->uni_class == OMCI_ME_VEIP && ptr == r->uni_inst)
			return OMCI_SERVICE_UNI;
		break;
	case 5:
		if (r->iw_class == OMCI_ME_GEM_IW_TP && ptr == r->iw_inst)
			return OMCI_SERVICE_IW;
		break;
	case 6:
		if (r->iw_class == OMCI_ME_MCAST_GEM_IW_TP && ptr == r->iw_inst)
			return OMCI_SERVICE_IW;
		break;
	}
	return -1;
}

static int omci_graph_emit(struct omci_graph_walk *w, struct omci_service_route *r)
{
	unsigned int i;
	int rc;

	memset(r->evto, 0, sizeof(r->evto));
	r->evto_mask = 0;
	for (i = 0; i < OMCI_STORE_MAX; i++) {
		const struct omci_me_inst *e = &w->onu->store[i];
		int stage;

		if (!e->used || e->class_id != OMCI_ME_EXT_VLAN || e->blen < 8)
			continue;
		stage = omci_graph_evto_stage(r, e->body[0], omci_graph_u16(e->body + 6));
		if (stage < 0)
			continue;
		/* G.988 allows zero or one extended VLAN ME per termination.
		 * Two competing instances cannot be ordered by creation time. */
		if (r->evto_mask & (1u << stage)) {
			w->stats->conflicts++;
			return 0;
		}
		if (!gpon_ext_vlan_find(&w->onu->vlan, e->inst) || e->blen < 32) {
			w->stats->unresolved++;
			return 0;
		}
		r->evto[stage] = e->inst;
		r->evto_mask |= 1u << stage;
	}
	rc = w->emit(w->ctx, r);
	if (rc)
		return rc;
	w->stats->routes++;
	w->stats->locked += !!(r->flags & OMCI_SERVICE_LOCKED);
	return 0;
}

static int omci_graph_bridge(struct omci_graph_walk *w,
			     const struct omci_service_route *base,
			     u8 ani_type, u16 ani_ptr, bool profile_known, u16 profile)
{
	unsigned int i, j;

	for (i = 0; i < OMCI_STORE_MAX; i++) {
		const struct omci_me_inst *ani = &w->onu->store[i];
		u16 bridge;

		if (!ani->used || ani->class_id != OMCI_ME_MAC_BRIDGE_PORT ||
		    ani->blen < 6 || ani->body[3] != ani_type ||
		    omci_graph_u16(ani->body + 4) != ani_ptr)
			continue;
		bridge = omci_graph_u16(ani->body);
		if ((profile_known && bridge != profile) ||
		    !omci_store_get(w->onu, OMCI_ME_MAC_BRIDGE_SVC, bridge)) {
			w->stats->unresolved++;
			continue;
		}
		for (j = 0; j < OMCI_STORE_MAX; j++) {
			const struct omci_me_inst *uni = &w->onu->store[j];
			struct omci_service_route r = *base;
			u16 cls;
			int rc;

			if (!uni->used || uni->class_id != OMCI_ME_MAC_BRIDGE_PORT ||
			    uni->blen < 6 || omci_graph_u16(uni->body) != bridge ||
			    (uni->body[3] != 1 && uni->body[3] != 11))
				continue;
			cls = uni->body[3] == 1 ? OMCI_ME_PPTP_ETH_UNI : OMCI_ME_VEIP;
			if (!omci_graph_uni(w, cls, omci_graph_u16(uni->body + 4), &r))
				continue;
			r.bridge = bridge;
			r.uni_bridge_port = uni->inst;
			r.ani_bridge_port = ani->inst;
			r.flags |= OMCI_SERVICE_BRIDGED;
			rc = omci_graph_emit(w, &r);
			if (rc)
				return rc;
		}
	}
	return 0;
}

static int omci_graph_mapper(struct omci_graph_walk *w,
			     struct omci_service_route *r,
			     const struct omci_me_inst *mapper)
{
	struct gpon_pbit_map map;
	unsigned int i;
	u16 other_class = r->iw_class == OMCI_ME_GEM_IW_TP ?
		OMCI_ME_MCAST_GEM_IW_TP : OMCI_ME_GEM_IW_TP;

	if (!mapper || !gpon_pbit_map_decode(mapper->body, mapper->blen, &map))
		goto unresolved;
	r->pbit_mask = 0;
	for (i = 0; i < 8; i++)
		if (map.iw_tp[i] != 0xffff && map.iw_tp[i] == r->iw_inst)
			r->pbit_mask |= 1u << i;
	if (!r->pbit_mask)
		return 0;
	/* Unlike a bridge port, a P-bit branch has no separate TP-type field.
	 * Do not choose one of two colliding IW classes by MIB insertion order. */
	if (omci_store_get(w->onu, other_class, r->iw_inst)) {
		w->stats->conflicts++;
		return 0;
	}
	r->flags |= OMCI_SERVICE_MAPPED;
	r->mapper = mapper->inst;
	if (!map.tp_type) {
		if (map.tp_ptr != 0xffff)
			goto unresolved;
		return omci_graph_bridge(w, r, 3, mapper->inst, false, 0);
	}
	if (map.tp_type != 1 && map.tp_type != 7) {
		w->stats->unsupported++;
		return 0;
	}
	if (r->iw_class == OMCI_ME_GEM_IW_TP && map.tp_type == 1) {
		const struct omci_me_inst *iw = omci_store_get(w->onu, r->iw_class, r->iw_inst);
		u16 ptr = omci_graph_u16(iw->body + 5);

		if (ptr && ptr != map.tp_ptr)
			goto unresolved;
	}
	if (!omci_graph_uni(w, map.tp_type == 1 ? OMCI_ME_PPTP_ETH_UNI : OMCI_ME_VEIP,
			    map.tp_ptr, r))
		return 0;
	return omci_graph_emit(w, r);
unresolved:
	w->stats->unresolved++;
	return 0;
}

static int omci_graph_iw(struct omci_graph_walk *w, const struct omci_me_inst *iw)
{
	struct omci_service_route r = { 0 };
	const struct omci_me_inst *ctp, *gal, *mapper;
	u16 profile;
	u8 option;
	unsigned int i;

	if (iw->blen < (iw->class_id == OMCI_ME_GEM_IW_TP ? 12 : 10))
		goto unresolved;
	r.iw_class = iw->class_id;
	r.iw_inst = iw->inst;
	r.ctp_inst = omci_graph_u16(iw->body);
	ctp = omci_store_get(w->onu, OMCI_ME_GEM_CTP, r.ctp_inst);
	if (!ctp || ctp->blen < 5)
		goto unresolved;
	r.gem_port = omci_graph_u16(ctp->body);
	r.direction = ctp->body[4];
	if (r.gem_port > 0xfff || !r.direction || r.direction > 3)
		goto unresolved;
	r.tcont_inst = omci_graph_u16(ctp->body + 2);
	if (omci_ctp_alloc(w->onu, ctp, &r.alloc_id) && r.alloc_id <= 0xfff)
		r.flags |= OMCI_SERVICE_ALLOC_KNOWN;
	else
		r.alloc_id = 0;
	r.pbit_mask = 0xff;
	option = iw->body[2];
	profile = omci_graph_u16(iw->body + 3);
	r.gal_inst = omci_graph_u16(iw->body + (iw->class_id == OMCI_ME_GEM_IW_TP ? 9 : 7));
	gal = omci_store_get(w->onu, OMCI_ME_GAL_ETH_PROF, r.gal_inst);
	if (gal && gal->blen >= 2) {
		r.gal_payload = omci_graph_u16(gal->body);
		r.flags |= OMCI_SERVICE_GAL_KNOWN;
	}
	if (iw->class_id == OMCI_ME_MCAST_GEM_IW_TP) {
		int rc;

		/* The default multicast model follows its explicit CTP. Additional
		 * address-table GEMs require their own table model and are not
		 * invented from the usual broadcast Port-ID. */
		if (option != 0 && option != 1 && option != 5) {
			w->stats->unsupported++;
			return 0;
		}
		r.direction &= 2;
		if (!r.direction)
			goto unresolved;
		r.flags |= OMCI_SERVICE_MULTICAST;
		rc = omci_graph_bridge(w, &r, 6, iw->inst, false, 0);
		if (rc)
			return rc;
		/* For multicast the profile pointer is not authoritative. Its
		 * bridge ports and mapper branches supply the relationships. */
		for (i = 0; i < OMCI_STORE_MAX; i++) {
			struct omci_service_route mapped = r;

			mapper = &w->onu->store[i];
			if (!mapper->used || mapper->class_id != OMCI_ME_PBIT_MAPPER)
				continue;
			rc = omci_graph_mapper(w, &mapped, mapper);
			if (rc)
				return rc;
		}
		return 0;
	}
	if (option == 6) {
		r.direction &= 2;
		if (!r.direction)
			goto unresolved;
		r.flags |= OMCI_SERVICE_BROADCAST;
		return omci_graph_bridge(w, &r, 5, iw->inst, false, 0);
	}
	if (option == 1)
		return omci_graph_bridge(w, &r, 5, iw->inst, true, profile);
	if (option != 5) {
		w->stats->unsupported++;
		return 0;
	}
	mapper = omci_store_get(w->onu, OMCI_ME_PBIT_MAPPER, profile);
	return omci_graph_mapper(w, &r, mapper);
unresolved:
	w->stats->unresolved++;
	return 0;
}

int omci_service_graph_walk(struct omci_onu *o, omci_service_route_fn emit,
			    void *ctx, struct omci_service_graph_stats *stats)
{
	struct omci_graph_walk w = { o, emit, ctx, stats };
	unsigned int i;
	int rc;

	if (!o || !emit || !stats)
		return -EINVAL;
	memset(stats, 0, sizeof(*stats));
	for (i = 0; i < OMCI_STORE_MAX; i++) {
		const struct omci_me_inst *e = &o->store[i];
		u32 before;

		if (!e->used || (e->class_id != OMCI_ME_GEM_IW_TP &&
				 e->class_id != OMCI_ME_MCAST_GEM_IW_TP))
			continue;
		stats->interworking_points++;
		before = (u32)stats->routes + stats->unresolved + stats->unsupported + stats->conflicts;
		rc = omci_graph_iw(&w, e);
		if (rc)
			return rc;
		if (before == (u32)stats->routes + stats->unresolved + stats->unsupported + stats->conflicts)
			stats->unresolved++;
	}
	return 0;
}

#include "gpon_omci_policy.h"

void omci_service_resource(struct omci_onu *onu, const struct omci_service_route *route,
			   struct omci_vlan_service *service)
{
	const struct omci_me_inst *ctp = omci_store_get(onu, OMCI_ME_GEM_CTP, route->ctp_inst);

	memset(service, 0, sizeof(*service));
	service->gem_port = route->gem_port;
	service->alloc_id = route->alloc_id;
	service->alloc_known = !!(route->flags & OMCI_SERVICE_ALLOC_KNOWN);
	if (ctp) {
		service->td_us_set = omci_ctp_td(onu, ctp, 7, &service->td_us);
		service->td_ds_set = omci_ctp_td(onu, ctp, 13, &service->td_ds);
	}
}

struct omci_policy_build {
	struct omci_onu *onu;
	struct omci_service_policy *policy;
};

static int omci_policy_program(struct omci_policy_build *b, u16 inst)
{
	struct omci_service_policy *p = b->policy;
	struct gpon_vlan_program *out;
	const struct omci_me_inst *e;
	const struct gpon_ext_vlan_inst *table;
	unsigned int i;

	for (i = 0; i < p->programs; i++)
		if (p->program[i].inst == inst)
			return i;
	if (p->programs == GPON_EXT_VLAN_MAX)
		return -ENOSPC;
	e = omci_store_get(b->onu, OMCI_ME_EXT_VLAN, inst);
	table = gpon_ext_vlan_find(&b->onu->vlan, inst);
	if (!e || e->blen != 32 || !table)
		return -EINVAL;
	out = &p->program[p->programs];
	out->inst = inst;
	out->input_tpid = omci_graph_u16(e->body + 1);
	out->output_tpid = omci_graph_u16(e->body + 3);
	out->downstream_mode = e->body[5];
	memcpy(out->dscp, e->body + 8, 24);
	out->rows = gpon_ext_vlan_nrow(&b->onu->vlan, inst);
	for (i = 0; i < out->rows; i++)
		memcpy(out->row[i], gpon_ext_vlan_raw(&b->onu->vlan, inst, i), GPON_EXT_VLAN_ROW_LEN);
	if (!gpon_vlan_program_valid(out))
		return -EOPNOTSUPP;
	return p->programs++;
}

static int omci_policy_filter_copy(struct omci_policy_build *b, u16 inst)
{
	struct omci_service_policy *p = b->policy;
	const struct omci_me_inst *e = omci_store_get(b->onu, OMCI_ME_VLAN_TAG_FILTER, inst);
	unsigned int i;

	if (!e)
		return OMCI_POLICY_ABSENT;
	for (i = 0; i < p->filters; i++)
		if (p->filter[i].inst == inst)
			return i;
	if (p->filters == OMCI_POLICY_FILTERS)
		return -ENOSPC;
	if (!gpon_vlan_admit_decode(e->body, e->blen, &p->filter[p->filters].filter) ||
	    p->filter[p->filters].filter.fwd_op > 0x21)
		return -EOPNOTSUPP;
	p->filter[p->filters].inst = inst;
	return p->filters++;
}

static u8 omci_policy_bridge_blocked(struct omci_onu *o, u16 inst)
{
	const struct omci_me_inst *e;
	u8 blocked = 0;
	unsigned int i;

	if (gpon_mac_filter_nrow(&o->vlan, inst))
		blocked |= OMCI_POLICY_MAC_FILTER;
	e = omci_store_get(o, OMCI_ME_PREASSIGN_FILTER, inst);
	for (i = 0; e && i < e->blen; i++)
		if (e->body[i])
			blocked |= OMCI_POLICY_PREASSIGN;
	return blocked;
}

static int omci_policy_collect(void *ctx, const struct omci_service_route *path)
{
	struct omci_policy_build *b = ctx;
	struct omci_service_policy *p = b->policy;
	struct omci_policy_route *r;
	unsigned int i;
	int index;

	if (p->routes == OMCI_POLICY_ROUTES)
		return -ENOSPC;
	r = &p->route[p->routes];
	r->path = *path;
	memset(r->program, OMCI_POLICY_ABSENT, sizeof(r->program));
	memset(r->filter, OMCI_POLICY_ABSENT, sizeof(r->filter));
	r->mapper = OMCI_POLICY_ABSENT;
	for (i = 0; i < OMCI_SERVICE_STAGE_N; i++) {
		if (!(path->evto_mask & (1u << i)))
			continue;
		index = omci_policy_program(b, path->evto[i]);
		if (index < 0)
			return index;
		r->program[i] = index;
	}
	if (path->flags & OMCI_SERVICE_MAPPED) {
		for (i = 0; i < p->mappers && p->mapper[i].inst != path->mapper; i++)
			;
		if (i == OMCI_POLICY_MAPPERS)
			return -ENOSPC;
		if (i == p->mappers) {
			struct omci_policy_mapper *m = &p->mapper[i];

			if (!omci_service_mapper(b->onu, path->mapper, m->iw, m->dscp,
					  &m->unmarked, &m->default_pbit))
				return -EINVAL;
			m->inst = path->mapper;
			p->mappers++;
		}
		r->mapper = i;
	}
	if (path->flags & OMCI_SERVICE_BRIDGED) {
		u16 port[2] = { path->uni_bridge_port, path->ani_bridge_port };

		for (i = 0; i < 2; i++) {
			index = omci_policy_filter_copy(b, port[i]);
			if (index < 0)
				return index;
			r->filter[i] = index;
			r->blocked |= omci_policy_bridge_blocked(b->onu, port[i]);
			if (index != OMCI_POLICY_ABSENT &&
			    p->filter[index].filter.fwd_op >= 0x16 && p->filter[index].filter.fwd_op <= 0x1b)
				r->blocked |= OMCI_POLICY_FDB_REQUIRED;
		}
	}
	/* Legacy ME 78 is a separate operation with different association rules.
	 * Until its executor is available, do not silently skip it on this ONU. */
	if (omci_mib_has_class(b->onu, OMCI_ME_VLAN_TAG_OP))
		r->blocked |= OMCI_POLICY_LEGACY_VLAN;
	p->routes++;
	return 0;
}

int omci_service_policy_build(struct omci_onu *o, struct omci_service_policy *p)
{
	struct omci_policy_build build = { o, p };
	int rc;

	if (!o || !p)
		return -EINVAL;
	memset(p, 0, sizeof(*p));
	rc = omci_service_graph_walk(o, omci_policy_collect, &build, &p->graph);
	if (!rc)
		p->ready = true;
	return rc;
}
