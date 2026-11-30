/* SPDX-License-Identifier: GPL-2.0-only */
/* Read-only service-policy snapshot. No MMIO, calibration, credentials or
 * packet-policy publication occurs while rendering this diagnostic. */
static void luna_service_cam_show(struct seq_file *s)
{
	struct luna_rx_cam_view view;
	unsigned int i;
	bool first = true;

	luna_rx_cam_snapshot(&view);
	seq_printf(s, "{\"ready\":%s,\"epoch\":\"%016llx\",\"bindings\":[",
		   view.ready ? "true" : "false", (unsigned long long)view.epoch);
	for (i = 0; i < LUNA_RX_BINDING_FLOWS; i++) {
		if (view.gem[i] == 0xffff)
			continue;
		seq_printf(s, "%s{\"flow\":%u,\"gem\":%u}", first ? "" : ",",
			   i, view.gem[i]);
		first = false;
	}
	seq_puts(s, "]}");
}

static int luna_service_policy_show(struct seq_file *s, void *unused)
{
	struct omci_service_policy *p;
	unsigned long flags;
	u8 installed[OMCI_POLICY_ROUTES], flow[OMCI_POLICY_ROUTES];
	u64 generation, instance;
	unsigned int i, j, k;
	int rc;
	bool available, active = false;

	(void)unused;
	p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	spin_lock_irqsave(&luna_omci_lock, flags);
	available = luna_omci.onu != NULL;
	rc = available ? omci_service_policy_build(luna_omci.onu, p) : -ENODEV;
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	if (p->routes > OMCI_POLICY_ROUTES) {
		kfree(p);
		return -EOVERFLOW;
	}
	generation = luna_packet_route_snapshot(p, installed, flow, &instance);
	for (i = 0; i < p->routes; i++)
		active |= installed[i] != 0;
	seq_printf(s, "{\"schema\":1,\"available\":%s,\"compiled\":%s,\"error\":%d,"
		   "\"policy_generation\":\"%016llx\",\"driver_instance\":\"%016llx\","
		   "\"packet_engine_active\":%s,\"graph\":{\"interworking_points\":%u,"
		   "\"routes\":%u,\"unresolved\":%u,\"unsupported\":%u,\"conflicts\":%u,\"locked\":%u},\"routes\":[",
		   available ? "true" : "false", p->ready ? "true" : "false", rc,
		   (unsigned long long)generation, (unsigned long long)instance,
		   active ? "true" : "false",
		   p->graph.interworking_points, p->graph.routes, p->graph.unresolved,
		   p->graph.unsupported, p->graph.conflicts, p->graph.locked);
	for (i = 0; i < p->routes; i++) {
		const struct omci_policy_route *r = &p->route[i];
		const struct omci_service_route *path = &r->path;

		seq_printf(s, "%s{\"uni_class\":%u,\"uni\":%u,\"gem\":%u,\"ctp\":%u,"
			   "\"iw_class\":%u,\"iw\":%u,\"direction\":%u,\"flags\":%u,\"blocked\":%u,\"installed\":%u,\"installed_flow\":",
			   i ? "," : "", path->uni_class, path->uni_inst, path->gem_port, path->ctp_inst,
			   path->iw_class, path->iw_inst, path->direction, path->flags, r->blocked,
			   installed[i]);
		if (installed[i])
			seq_printf(s, "%u", flow[i]);
		else
			seq_puts(s, "null");
		seq_puts(s, ",\"alloc\":");
		if (path->flags & OMCI_SERVICE_ALLOC_KNOWN)
			seq_printf(s, "%u", path->alloc_id);
		else
			seq_puts(s, "null");
		seq_puts(s, ",\"bridge\":");
		if (path->flags & OMCI_SERVICE_BRIDGED)
			seq_printf(s, "%u", path->bridge);
		else
			seq_puts(s, "null");
		seq_puts(s, ",\"mapper\":");
		if (path->flags & OMCI_SERVICE_MAPPED)
			seq_printf(s, "%u", path->mapper);
		else
			seq_puts(s, "null");
		seq_printf(s, ",\"pbit_mask\":%u,\"programs\":[", path->pbit_mask);
		for (j = 0; j < OMCI_SERVICE_STAGE_N; j++) {
			if (j)
				seq_putc(s, ',');
			if (r->program[j] == OMCI_POLICY_ABSENT)
				seq_puts(s, "null");
			else
				seq_printf(s, "%u", r->program[j]);
		}
		seq_puts(s, "],\"legacy\":[");
		for (j = 0; j < OMCI_SERVICE_STAGE_N; j++) {
			if (j)
				seq_putc(s, ',');
			if (!(r->legacy_mask & (1u << j)))
				seq_puts(s, "null");
			else
				seq_printf(s, "%u", r->legacy[j]);
		}
		seq_puts(s, "],\"filters\":[");
		for (j = 0; j < 2; j++) {
			if (j)
				seq_putc(s, ',');
			if (r->filter[j] == OMCI_POLICY_ABSENT)
				seq_puts(s, "null");
			else
				seq_printf(s, "%u", r->filter[j]);
		}
		seq_puts(s, "]}");
	}
	seq_puts(s, "],\"programs\":[");
	for (i = 0; i < p->programs; i++) {
		const struct gpon_vlan_program *v = &p->program[i];

		seq_printf(s, "%s{\"inst\":%u,\"input_tpid\":%u,\"output_tpid\":%u,\"downstream_mode\":%u,\"rows\":[",
			   i ? "," : "", v->inst, v->input_tpid, v->output_tpid, v->downstream_mode);
		for (j = 0; j < v->rows; j++) {
			seq_puts(s, j ? ",\"" : "\"");
			for (k = 0; k < GPON_EXT_VLAN_ROW_LEN; k++)
				seq_printf(s, "%02x", v->row[j][k]);
			seq_putc(s, '"');
		}
		seq_puts(s, "]}");
	}
	seq_puts(s, "],\"legacy\":[");
	for (i = 0; i < p->legacy_programs; i++) {
		const struct gpon_legacy_vlan_program *v = &p->legacy[i];

		seq_printf(s, "%s{\"inst\":%u,\"tci\":%u,\"upstream_mode\":%u,\"downstream_mode\":%u}",
			   i ? "," : "", v->inst, v->tci, v->upstream_mode, v->downstream_mode);
	}
	seq_puts(s, "],\"filters\":[");
	for (i = 0; i < p->filters; i++) {
		const struct omci_policy_filter *f = &p->filter[i];

		seq_printf(s, "%s{\"inst\":%u,\"operation\":%u,\"tci\":[",
			   i ? "," : "", f->inst, f->filter.fwd_op);
		for (j = 0; j < f->filter.n; j++)
			seq_printf(s, "%s%u", j ? "," : "", f->filter.tci[j]);
		seq_puts(s, "]}");
	}
	seq_puts(s, "],\"downstream_cam\":");
	luna_service_cam_show(s);
	seq_puts(s, "}\n");
	kfree(p);
	return 0;
}
