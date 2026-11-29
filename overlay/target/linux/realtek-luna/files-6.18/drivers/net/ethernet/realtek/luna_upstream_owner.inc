/* SPDX-License-Identifier: GPL-2.0-only */
/* The caller holds the lifecycle, FSM and OMCI locks. No MMIO and no
 * first-service fallback. A successful observation grants no hardware lease. */
struct luna_upstream_owner {
	u16 gem, alloc;
	u8 flow, qid;
};

static bool luna_upstream_owner_locked(u16 vid, struct luna_upstream_owner *out)
{
	struct omci_upstream_binding b;
	struct luna_upstream_owner found = {};
	unsigned int i, owners = 0;
	u8 published = luna_gpon_svc_flow(vid);

	if (!luna_hg1 || !luna_gpon_data_ready() || luna_packet_managed() || luna_data.error ||
	    luna_omci.offload_vid_hold || luna_omci.offload_retry ||
	    !omci_explicit_upstream(luna_omci.onu, vid, gpon_omcc_gem_port,
				    GPON_MCAST_GEM, &b))
		return false;

	if (luna_data.armed.installed && luna_data.armed.gem == b.gem) {
		int a = luna_alloc_slot(luna_data.tcont);

		if (a < 0 || !luna_idle_owned[a] || !luna_idle_ready[a] || luna_idle_alloc[a] != b.alloc ||
		    published || !luna_data.armed.alloc_bound || luna_data.armed.rides_omcc ||
		    luna_data.armed.alloc != b.alloc || !luna_data_queue_geometry_ok() ||
		    !luna_data.queue_dirty || !luna_data.sid_dirty || !luna_data.stamp_dirty ||
		    !luna_data.gem_dirty ||
		    luna_omci.binding.provisional || !luna_omci.binding.gem_present ||
		    !luna_omci.binding.alloc_known || luna_omci.binding.gem_inst != b.ctp ||
		    luna_omci.binding.gem_port != b.gem ||
		    luna_omci.binding.alloc_id != b.alloc ||
		    get_unaligned_be16(luna_omci.onu->id.wan_vlan) != vid)
			return false;
		found.flow = GPON_DATA_FLOW;
		found.qid = luna_data_qid;
		owners++;
	}
	for (i = 0; i < LUNA_SVC_N; i++) {
		int a;

		if (!luna_svc_owned[i] || luna_svc_downstream[i] || luna_svc_gem[i] != b.gem)
			continue;
		a = luna_alloc_slot(luna_svc_tcont[i]);
		if (a < 0 || !luna_svc_ready[i] || !luna_idle_owned[a] || !luna_idle_ready[a] ||
		    luna_idle_alloc[a] != b.alloc || !luna_svc_geometry_ok(i) ||
		    published != luna_svc_flow(i))
			return false;
		found.flow = luna_svc_flow(i);
		found.qid = luna_svc_qid(i);
		owners++;
	}
	if (owners != 1)
		return false;
	/* Refuse a conflicting VID projection even if CPU TX would take the first. */
	for (i = 0; i < LUNA_SVC_VIDS; i++) {
		u32 entry = READ_ONCE(luna_svc_vid_flow[i]);

		if (!entry)
			break;
		if (entry >> 8 == vid && (entry & 0xff) != found.flow)
			return false;
	}
	found.gem = b.gem;
	found.alloc = b.alloc;
	*out = found;
	return true;
}
