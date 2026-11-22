/* SPDX-License-Identifier: GPL-2.0-only */
/* Downstream GEMs share the flow ledger, but own neither an Alloc-ID nor an
 * upstream queue. The FSM serializes this code and the bidirectional owners.
 * CAM completion is not a certificate that old packets left the ASIC. */
static int luna_svc_downstream_install(unsigned int i, u16 gem, u8 attributes)
{
	unsigned int k;
	u8 flow;
	int rc;

	if (i >= LUNA_SVC_N || gem > 0xfff || gem == gpon_omcc_gem_port ||
	    (attributes != 2 && attributes != 3))
		return -EINVAL;
	flow = luna_svc_flow(i);
	if (luna_svc_owned[i] || flow >= swc->classify_sid_num ||
	    luna_ds_crypto.state[flow] != LUNA_DS_UNUSED ||
	    pi_packed_get(PI_PON_SIDVALID, flow, 1))
		return -EBUSY;
	if (luna_data.gem_dirty && luna_data.armed.gem == gem)
		return -EADDRINUSE;
	for (k = 0; k < LUNA_SVC_N; k++)
		if (luna_svc_owned[k] && luna_svc_gem[k] == gem)
			return -EADDRINUSE;
	/* A software ledger cannot authorize overwriting an untracked CAM.
	 * Audit before the first write, including duplicate wire identities. */
	for (k = 0; k < LUNA_DS_FLOWS; k++) {
		if (luna_ds_crypto.state[k] != LUNA_DS_UNUSED && luna_ds_crypto.port[k] == gem)
			return -EADDRINUSE;
		rc = gpon_ds_cam_read(k);
		if (rc < 0)
			return rc;
		if ((rc & BIT(16)) && (rc & 0xfff) == gem)
			return -EADDRINUSE;
		if ((rc & BIT(16)) && k == flow)
			return -EBUSY;
	}
	rc = luna_data_offload_quiesce(false);
	if (rc)
		return rc;
	luna_svc_gem[i] = gem;
	luna_svc_tcont[i] = luna_svc_queue[i] = 0;
	luna_svc_downstream[i] = true;
	luna_svc_ready[i] = false;
	luna_svc_owned[i] = true;
	/* Receive queue zero is the existing CPU delivery path. Configure it
	 * before making the CAM visible; never enable an upstream classifier. */
	pi_packed_set(PI_PON_SID_Q_MAP_DS, flow, 2, 0);
	if (pi_packed_get(PI_PON_SID_Q_MAP_DS, flow, 2))
		return -EIO;
	rc = luna_ds_port_install(flow, gem, attributes);
	if (rc)
		return rc;
	luna_svc_ready[i] = true;
	return 0;
}

static int luna_svc_downstream_assign(u16 gem, u8 attributes)
{
	struct luna_svc_slot_search search = { };
	unsigned int i;
	int rc;

	while ((i = luna_svc_next_free(&search, gem)) < LUNA_SVC_N) {
		rc = luna_svc_downstream_install(i, gem, attributes);
		if (rc != -EBUSY)
			return rc;
	}
	return -EBUSY;
}
