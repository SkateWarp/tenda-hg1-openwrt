/* SPDX-License-Identifier: GPL-2.0-only */
/* Allocation, queue and GEM lifetimes are independent. The optical worker
 * serializes this ledger; TX reads only a published map and uses tx_idle before
 * an owner can be retired. Uncertain hardware writes retain their owner. */

static bool luna_queue_armed(u8 qid)
{
	return (pi_rd(PI_PON_QID_PIR_RATE + qid * PI_QID_RATE_STRIDE) & 0x3ffff) == 0x3ffff &&
	       !(pi_rd(PI_PON_QID_CIR_RATE + qid * PI_QID_RATE_STRIDE) & 0x3ffff) &&
	       !pi_packed_get(PI_PON_WFQ_TYPE, qid, 1) &&
	       pi_packed_get(PI_PON_WFQ_WEIGHT, qid, 10) == 1;
}

static int luna_alloc_slot(u8 tcont)
{
	return tcont >= LUNA_IDLE_TCONT_FIRST &&
	       tcont < LUNA_IDLE_TCONT_FIRST + LUNA_IDLE_TCONT_N ?
	       tcont - LUNA_IDLE_TCONT_FIRST : -EINVAL;
}

static int luna_alloc_find(u16 alloc)
{
	unsigned int i;

	for (i = 0; i < LUNA_IDLE_TCONT_N; i++)
		if (luna_idle_owned[i] && luna_idle_alloc[i] == alloc)
			return i;
	return -ENOENT;
}

/* Scheduler queue bits are shared by every T-CONT in a physical group.
 * Include hardware members we do not own, plus submitted-but-uncertain owners.
 * The OMCI queue ME number is never a physical queue index. */
static bool luna_queue_geometry(u8 tcont, unsigned int *base, unsigned int *n)
{
	if (luna_alloc_slot(tcont) < 0 || !swc->tcont_group ||
	    swc->tcont_group > 32 || !swc->tcont_queue_max ||
	    swc->tcont_queue_max > 32 || swc->sch_qmap_bits < swc->tcont_queue_max)
		return false;
	*n = swc->tcont_queue_max;
	*base = *n * (tcont / swc->tcont_group);
	return *base + *n <= 128 &&
	       (tcont / swc->tcont_group + 1) * swc->tcont_group <= 32;
}

static int luna_pick_queue(u8 tcont, bool pair)
{
	unsigned int base, n, group, i, q;
	u32 used = 0;

	if (!luna_queue_geometry(tcont, &base, &n))
		return -EINVAL;
	group = tcont / swc->tcont_group * swc->tcont_group;
	for (i = group; i < group + swc->tcont_group; i++)
		used |= pi_packed_get(PI_PON_SCH_QMAP, i, swc->sch_qmap_bits);
	for (q = 0; q < n; q++) {
		unsigned int physical = base + q;

		if (physical == GPON_OMCC_PHYS_QID || physical == swc->scratch_phys_qid ||
		    (luna_data.queue_dirty &&
		     (physical == luna_data_qid || physical == (unsigned int)luna_data_qid + 1)))
			used |= BIT(q);
		for (i = 0; i < LUNA_SVC_N; i++)
			if (luna_svc_owned[i] && !luna_svc_downstream[i] && luna_svc_qid(i) == physical)
				used |= BIT(q);
	}
	for (q = 0; q + (pair ? 1 : 0) < n; q++)
		if (!(used & BIT(q)) && (!pair || !(used & BIT(q + 1))))
			return base + q;
	return -ENOSPC;
}

static bool luna_svc_geometry_ok(unsigned int i)
{
	u8 qid;
	unsigned int base, n;

	if (i >= LUNA_SVC_N || luna_svc_downstream[i] || luna_alloc_slot(luna_svc_tcont[i]) < 0 ||
	    luna_svc_flow(i) >= swc->classify_sid_num)
		return false;
	qid = luna_svc_qid(i);
	if (!luna_queue_geometry(luna_svc_tcont[i], &base, &n))
		return false;
	return qid >= base && qid < base + n && qid <= 0x7f &&
	       qid != GPON_OMCC_PHYS_QID && qid != swc->scratch_phys_qid &&
	       (!luna_data.queue_dirty || (qid != luna_data_qid && qid != luna_data_qid + 1));
}

static bool luna_data_queue_geometry_ok(void)
{
	unsigned int base, n, i, qid = luna_data_qid;

	if (!luna_data.alloc_dirty || luna_data.armed.rides_omcc ||
	    !luna_queue_geometry(luna_data.tcont, &base, &n) ||
	    qid < base || qid + 1 >= base + n ||
	    qid == GPON_OMCC_PHYS_QID || qid + 1 == GPON_OMCC_PHYS_QID ||
	    qid == swc->scratch_phys_qid || qid + 1 == swc->scratch_phys_qid)
		return false;
	for (i = 0; i < LUNA_SVC_N; i++)
		if (luna_svc_owned[i] && !luna_svc_downstream[i] &&
		    (luna_svc_qid(i) == qid || luna_svc_qid(i) == qid + 1))
			return false;
	return true;
}

static void luna_svc_unpublish(unsigned int i)
{
	struct luna_upstream_lease lease;
	unsigned int k;

	/* Revocation closes the use callback first. Teardown separately waits
	 * for complete producer cleanup before freeing any physical resource. */
	if (luna_lease_read(&lease) && lease.flow == luna_svc_flow(i))
		luna_data_offload_quiesce(false);

	luna_packet_withdraw_flow(luna_svc_flow(i));
	luna_svc_ready[i] = false;
	/* Revoke software RX before an offload or TX fence can defer cleanup.
	 * Encryption reconciliation must not republish this retiring binding. */
	luna_ds_port_retiring(luna_svc_flow(i));
	for (k = 0; k < LUNA_SVC_VIDS; k++)
		if ((READ_ONCE(luna_svc_vid_flow[k]) & 0xff) == luna_svc_flow(i))
			/* Flow zero and a VID outside the 12-bit wire range.
			 * Keep later mappings reachable until the next publication. */
			WRITE_ONCE(luna_svc_vid_flow[k], BIT(31));
}

static unsigned int luna_svc_projection(const struct omci_vlan_service *svc, unsigned int n,
					u32 *map)
{
	unsigned int i, k, m = 0;

	for (k = 0; k < n; k++)
		for (i = 0; i < LUNA_SVC_N && m < LUNA_SVC_VIDS; i++) {
			int a = luna_alloc_slot(luna_svc_tcont[i]);

			if (luna_svc_owned[i] && luna_svc_ready[i] && a >= 0 &&
			    luna_idle_owned[a] && luna_idle_ready[a] && svc[k].alloc_known &&
			    luna_idle_alloc[a] == svc[k].alloc_id && luna_svc_gem[i] == svc[k].gem_port)
				map[m++] = (u32)svc[k].vid << 8 | luna_svc_flow(i);
		}
	return m;
}

static bool luna_lease_projection_matches(const struct luna_upstream_lease *s,
					  const u32 *map, unsigned int entries)
{
	bool present = false;
	unsigned int i;

	for (i = 0; i < entries; i++) {
		if (map[i] >> 8 != s->vid)
			continue;
		if ((map[i] & 0xff) != s->flow)
			return false;
		present = true;
	}
	/* Only auxiliary flows have entries in the software selector. */
	return s->flow == GPON_DATA_FLOW ? !present : present;
}

static void luna_svc_publish(const struct omci_vlan_service *svc, unsigned int n)
{
	/* FSM-owned scratch; no 256-byte growth on the MIPS timer stack. */
	static u32 projected[LUNA_SVC_VIDS];
	struct luna_upstream_lease lease;
	unsigned int k, entries = luna_svc_projection(svc, n, projected);

	if (luna_lease_read(&lease) && !luna_lease_projection_matches(&lease, projected, entries) &&
	    luna_data_offload_quiesce(false))
		return;
	for (k = 0; k < entries; k++)
		WRITE_ONCE(luna_svc_vid_flow[k], projected[k]);
	/* Grow from the front and shrink from the back. Zero marks the end;
	 * an individually withdrawn mapping remains a nonzero hole. */
	for (k = LUNA_SVC_VIDS; k > entries; k--)
		WRITE_ONCE(luna_svc_vid_flow[k - 1], 0);
}

static int luna_svc_teardown(unsigned int i)
{
	u8 tcont, flow, qid;
	u32 qmap;
	int rc;

	if (i >= LUNA_SVC_N)
		return -EINVAL;
	luna_svc_unpublish(i);
	if (!luna_svc_owned[i])
		return 0;
	if (luna_svc_downstream[i]) {
		/* This owner never publishes an upstream SID or acquires a queue.
		 * Its CAM identity still remains owned after uncertain completion. */
		rc = luna_data_offload_quiesce(false);
		if (!rc)
			rc = gpon_ds_cam_clean(luna_svc_flow(i));
		if (rc)
			return rc;
		goto released;
	}
	if (!luna_svc_geometry_ok(i))
		return -EBUSY;
	tcont = luna_svc_tcont[i]; flow = luna_svc_flow(i); qid = luna_svc_qid(i);
	rc = luna_data_offload_quiesce(false);
	if (rc)
		return rc;
	if (!luna_omci.tx_idle)
		return -ENODEV;
	rc = luna_omci.tx_idle(luna_omci.cookie, flow);
	if (rc)
		return rc;
	pi_packed_set(PI_PON_SIDVALID, flow, 1, 0);
	if (pi_packed_get(PI_PON_SIDVALID, flow, 1))
		return -EIO;
	/* DMA completion does not empty the PON queue. Keep the old GEM stamp
	 * until draining and the per-SID page sample have both completed. */
	rc = luna_queue_drain(qid);
	if (!rc)
		rc = luna_flow_pages_idle(flow);
	if (rc)
		return rc;
	qmap = pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits);
	qmap &= ~BIT(qid % swc->tcont_queue_max);
	pi_packed_set(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits, qmap);
	if (pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits) != qmap)
		return -EIO;
	if (!gpon_gtc_us_gem_stamp(&gpon_io, &luna_gpon_chip.gtc, flow, 0))
		return -ENODEV;
	if (gpon_rd(reg_at(luna_gpon_chip.gtc.gem_us_port_map) +
		    flow * luna_gpon_chip.gtc.gem_us_port_stride) & 0xfff)
		return -EIO;
	rc = gpon_ds_cam_clean(flow);
	if (rc)
		return rc;
released:
	luna_svc_owned[i] = false;
	luna_svc_downstream[i] = false;
	luna_svc_gem[i] = 0;
	luna_svc_tcont[i] = luna_svc_queue[i] = 0;
	return 0;
}

static int luna_svc_install(unsigned int i, u8 tcont, u16 gem)
{
	unsigned int k;
	u8 flow;
	u32 qmap;
	int a = luna_alloc_slot(tcont), qid, rc;

	if (i >= LUNA_SVC_N || a < 0 || !luna_idle_ready[a] || !luna_idle_owned[a] || gem > 0xfff)
		return -EINVAL;
	flow = luna_svc_flow(i);
	if (luna_svc_owned[i] || flow >= swc->classify_sid_num ||
	    (luna_data.gem_dirty && luna_data.armed.gem == gem))
		return -EBUSY;
	for (k = 0; k < LUNA_SVC_N; k++)
		if (luna_svc_owned[k] && luna_svc_gem[k] == gem)
			return -EBUSY;
	qid = luna_pick_queue(tcont, false);
	if (qid < 0)
		return qid;
	rc = luna_data_offload_quiesce(false);
	if (rc)
		return rc;
	luna_svc_ready[i] = false;
	luna_svc_downstream[i] = false;
	luna_svc_gem[i] = gem;
	luna_svc_tcont[i] = tcont;
	luna_svc_queue[i] = qid;
	luna_svc_owned[i] = true;
	rc = luna_queue_drain(qid);
	if (rc)
		return rc;
	luna_queue_arm(qid);
	qmap = pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits) |
	       BIT(qid % swc->tcont_queue_max);
	pi_packed_set(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits, qmap);
	if (!luna_queue_armed(qid) ||
	    pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits) != qmap)
		return -EIO;
	if (!gpon_gtc_us_gem_stamp(&gpon_io, &luna_gpon_chip.gtc, flow, gpon_gem_us_port_id(gem)))
		return -ENODEV;
	if ((gpon_rd(reg_at(luna_gpon_chip.gtc.gem_us_port_map) +
		     flow * luna_gpon_chip.gtc.gem_us_port_stride) & 0xfff) != gem)
		return -EIO;
	rc = luna_ds_port_install(flow, gem, 0x2);
	if (rc)
		return rc;
	rc = gpon_ds_cam_read(flow);
	if (rc < 0 || !(rc & BIT(16)) || (rc & 0xfff) != gem)
		return rc < 0 ? rc : -EIO;
	pi_packed_set(PI_PON_SID2QID, flow, 7, qid);
	pi_packed_set(PI_PON_SID_Q_MAP_DS, flow, 2, 0);
	if ((gpon_rd(GPON_GTC_DS_TRAFFIC_CFG + flow * DS_TRAFFIC_CFG_STRIDE) & 0x1f) !=
	    (0x2 | (luna_ds_encrypted(gem) ? LUNA_DS_AES : 0)) ||
	    pi_packed_get(PI_PON_SID2QID, flow, 7) != (u32)qid ||
	    pi_packed_get(PI_PON_SID_Q_MAP_DS, flow, 2))
		return -EIO;
	pi_packed_set(PI_PON_SIDVALID, flow, 1, 1);
	if (relatch_us)
		luna_us_classify_edge();
	if (pi_packed_get(PI_PON_SIDVALID, flow, 1) != 1)
		return -EIO;
	luna_svc_ready[i] = true;
	return 0;
}

/* Conflicting requests for one wire GEM cannot acquire a second owner. */
static bool luna_svc_request(const struct omci_vlan_service *svc, unsigned int n,
			     u16 gem, u16 *alloc)
{
	unsigned int k;
	bool found = false;

	for (k = 0; k < n; k++)
		if (svc[k].gem_port == gem && svc[k].alloc_known) {
			if (found && *alloc != svc[k].alloc_id)
				return false;
			*alloc = svc[k].alloc_id;
			found = true;
		}
	return found;
}

enum luna_svc_slot_preference {
	LUNA_SVC_SAME_GEM,
	LUNA_SVC_UNTRIED,
	LUNA_SVC_RECYCLED,
};

struct luna_svc_slot_search {
	enum luna_svc_slot_preference preference;
	unsigned int next;
};

static enum luna_svc_slot_preference luna_svc_slot_preference(unsigned int slot, u16 gem)
{
	unsigned int flow = luna_svc_flow(slot);
	u32 bit = BIT(flow % 32);

	if (!(luna_ds_crypto.cam_attempted[flow / 32] & bit))
		return LUNA_SVC_UNTRIED;
	if ((luna_ds_crypto.cam_confirmed[flow / 32] & bit) &&
	    luna_ds_crypto.port[flow] == gem)
		return LUNA_SVC_SAME_GEM;
	return LUNA_SVC_RECYCLED;
}

/* Preference only. The chosen installer must still acquire and verify
 * the hardware resources. Exhausting the unused slots keeps existing
 * capacity and permits normal reuse after retirement. */
static unsigned int luna_svc_next_free(struct luna_svc_slot_search *search, u16 gem)
{
	for (; search->preference <= LUNA_SVC_RECYCLED; search->preference++) {
		while (search->next < LUNA_SVC_N) {
			unsigned int i = search->next++;

			if (!luna_svc_owned[i] &&
			    luna_svc_slot_preference(i, gem) == search->preference)
				return i;
		}
		search->next = 0;
	}
	return LUNA_SVC_N;
}

/* A remembered binding ranks candidates; only the present hardware state
 * can establish that a different owner has left the chosen row free. */
static int luna_svc_pick_bidirectional(u16 gem)
{
	struct luna_svc_slot_search search = { };
	unsigned int i;

	while ((i = luna_svc_next_free(&search, gem)) < LUNA_SVC_N) {
		unsigned int flow = luna_svc_flow(i);
		int cam;

		if (flow >= swc->classify_sid_num)
			continue;
		if (luna_ds_crypto.state[flow] != LUNA_DS_UNUSED) {
			if (luna_ds_crypto.port[flow] == gem)
				return -EADDRINUSE;
			continue;
		}
		cam = gpon_ds_cam_read(flow);
		if (cam < 0)
			return cam;
		if (cam & BIT(16)) {
			if ((cam & 0xfff) == gem)
				return -EADDRINUSE;
			continue;
		}
		if (!pi_packed_get(PI_PON_SIDVALID, flow, 1))
			return i;
	}
	return -ENOSPC;
}

static void luna_services_sync(const struct omci_vlan_service *svc, unsigned int n)
{
	unsigned int i, k;

	for (i = 0; i < LUNA_SVC_N; i++) {
		u16 alloc = 0;
		int a = luna_alloc_slot(luna_svc_tcont[i]);

		/* Receive-only owners are upgraded one at a time in the install
		 * pass. A free queue here is not yet reserved for this owner. */
		if (!luna_svc_owned[i] || luna_svc_downstream[i])
			continue;
		if (luna_svc_ready[i] && a >= 0 && luna_idle_ready[a] &&
		    luna_svc_request(svc, n, luna_svc_gem[i], &alloc) && luna_idle_alloc[a] == alloc)
			continue;
		luna_svc_teardown(i);
	}
	for (k = 0; k < n; k++) {
		u16 alloc = 0, gem = svc[k].gem_port;
		int a, rc;

		if (!luna_svc_request(svc, n, gem, &alloc) ||
		    (luna_data.gem_dirty && luna_data.armed.gem == gem))
			continue;
		a = luna_alloc_find(alloc);
		if (a < 0 || !luna_idle_ready[a])
			continue;
		for (i = 0; i < LUNA_SVC_N; i++)
			if (luna_svc_owned[i] && luna_svc_gem[i] == gem)
				break;
		if (i != LUNA_SVC_N) {
			if (!luna_svc_downstream[i] ||
			    luna_pick_queue(LUNA_IDLE_TCONT_FIRST + a, false) < 0)
				continue;
			/* Reserve this GEM's queue before considering another handoff.
			 * Teardown failure retains the old owner and forbids replacement. */
			if (luna_svc_teardown(i))
				continue;
		} else {
			/* A later request may upgrade an existing receive-only slot. */
			rc = luna_svc_pick_bidirectional(gem);
			if (rc < 0)
				continue;
			i = rc;
		}
		rc = luna_svc_install(i, LUNA_IDLE_TCONT_FIRST + a, gem);
		if (rc && rc != -EAGAIN)
			pr_warn_ratelimited("luna-gpon: service GEM %u allocation %u install failed (%d); owner retained\n",
					    gem, alloc, rc);
	}
	luna_svc_publish(svc, n);
}

static int luna_svc_release_gem(u16 gem)
{
	unsigned int i;
	int rc;

	for (i = 0; i < LUNA_SVC_N; i++)
		if (luna_svc_owned[i] && luna_svc_gem[i] == gem) {
			rc = luna_svc_teardown(i);
			if (rc)
				return rc;
		}
	return 0;
}

static void luna_data_offload_reconcile(void)
{
	unsigned int i;

	if (!luna_omci.offload)
		return;
	if (luna_omci.offload_vid_hold || READ_ONCE(luna_lease_retiring))
		goto close;
	/* The software packet policy must also see accelerated traffic. The
	 * current L34 rules do not encode its filters, mapper and tag treatments. */
	if (READ_ONCE(luna_packet_enabled) || luna_gpon_packet_wire_mode())
		goto close;
	/* The worker can finish between a deferred install and this callback.
	 * Keep its acknowledgement for the next poll instead of reopening an
	 * engine which the unclaimed service would immediately need to close. */
	if (luna_omci.offload_retry) {
		luna_omci.offload_retry = false;
		goto close;
	}
	if (!luna_gpon_data_ready())
		goto close;
	for (i = 0; i < LUNA_SVC_N; i++)
		if (luna_svc_owned[i] && !luna_svc_ready[i])
			goto close;
	for (i = 0; i < LUNA_IDLE_TCONT_N; i++)
		if (luna_idle_owned[i] && !luna_idle_ready[i])
			goto close;
	luna_omci.offload->resume(luna_omci.cookie);
	return;
close:
	luna_data_offload_quiesce(false);
}

static int luna_idle_slot_free(unsigned int i)
{
	u8 tcont = LUNA_IDLE_TCONT_FIRST + i;
	unsigned int k;
	int rc;

	if (i >= LUNA_IDLE_TCONT_N)
		return -EINVAL;
	luna_idle_ready[i] = false;
	for (k = 0; k < LUNA_SVC_N; k++)
		if (luna_svc_owned[k] && luna_svc_tcont[k] == tcont)
			luna_svc_unpublish(k);
	if (luna_data.alloc_dirty && luna_data.tcont == tcont) {
		rc = luna_data_retire();
		if (rc)
			return rc;
	}
	for (k = 0; k < LUNA_SVC_N; k++)
		if (luna_svc_owned[k] && luna_svc_tcont[k] == tcont) {
			rc = luna_svc_teardown(k);
			if (rc)
				return rc;
		}
	if (!luna_idle_owned[i])
		return 0;
	if (pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits))
		return -EBUSY;
	pi_packed_set(PI_PON_TCONT_EN, tcont, 1, 0);
	if (pi_packed_get(PI_PON_TCONT_EN, tcont, 1))
		return -EIO;
	rc = luna_cam_xact(LUNA_CAM_ALLOC, GPON_GTC_CAM_OP_CLEAN, tcont, NULL, NULL);
	if (rc)
		return rc;
	rc = gpon_alloc_cam_read(tcont);
	if (rc < 0 || (rc & BIT(16)))
		return rc < 0 ? rc : -EIO;
	luna_idle_owned[i] = false;
	luna_idle_alloc[i] = 0;
	return 0;
}

static int luna_idle_retire_all(void)
{
	unsigned int i;
	int rc;

	/* Global management reconfiguration also retires owners without a
	 * T-CONT. Releasing one allocation alone must not touch these services. */
	for (i = 0; i < LUNA_SVC_N; i++)
		if (luna_svc_owned[i] && luna_svc_downstream[i]) {
			rc = luna_svc_teardown(i);
			if (rc)
				return rc;
		}
	for (i = 0; i < LUNA_IDLE_TCONT_N; i++) {
		rc = luna_idle_slot_free(i);
		if (rc)
			return rc;
	}
	return 0;
}

static int luna_idle_release(u16 alloc)
{
	int i = luna_alloc_find(alloc);

	return i < 0 ? 0 : luna_idle_slot_free(i);
}

static bool luna_idle_holds(u16 alloc)
{
	return luna_alloc_find(alloc) >= 0;
}

static int luna_idle_install(unsigned int i, u16 alloc)
{
	u8 tcont = LUNA_IDLE_TCONT_FIRST + i;
	unsigned int k, base, n;
	int rc;

	if (i >= LUNA_IDLE_TCONT_N || !gpon_data_alloc_valid(alloc) ||
	    luna_idle_owned[i] || luna_idle_holds(alloc) ||
	    !luna_queue_geometry(tcont, &base, &n) ||
	    pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits))
		return -EBUSY;
	for (k = 0; k < LUNA_SVC_N; k++)
		if (luna_svc_owned[k] && luna_svc_tcont[k] == tcont)
			return -EBUSY;
	/* An untracked CAM entry still belongs to somebody. Only the explicit
	 * reset path may clear it; allocation must not overwrite it. */
	rc = gpon_alloc_cam_read(tcont);
	if (rc < 0 || (rc & BIT(16)))
		return rc < 0 ? rc : -EBUSY;
	luna_idle_alloc[i] = alloc;
	luna_idle_owned[i] = true;
	luna_idle_ready[i] = false;
	rc = luna_alloc_cam_write(tcont, alloc);
	if (rc)
		return rc;
	rc = gpon_alloc_cam_read(tcont);
	if (rc < 0 || !(rc & BIT(16)) || (rc & 0xfff) != alloc)
		return rc < 0 ? rc : -EIO;
	pi_packed_set(PI_PON_TCONT_EN, tcont, 1, 1);
	if (pi_packed_get(PI_PON_TCONT_EN, tcont, 1) != 1)
		return -EIO;
	luna_idle_ready[i] = true;
	return 0;
}

/* Skip unavailable physical slots without changing their queue maps or CAMs.
 * A failed write keeps its ledger entry and stops this attempt for recovery. */
static int luna_alloc_acquire(u16 alloc)
{
	int i = luna_alloc_find(alloc), rc;

	if (!gpon_data_alloc_valid(alloc))
		return -EINVAL;
	if (i >= 0)
		return luna_idle_ready[i] ? i : -EAGAIN;
	/* A foreign binding of this Alloc-ID cannot gain a duplicate here. */
	for (i = 0; i < LUNA_IDLE_TCONT_N; i++) {
		if (luna_idle_owned[i])
			continue;
		rc = gpon_alloc_cam_read(LUNA_IDLE_TCONT_FIRST + i);
		if (rc < 0)
			return rc;
		if ((rc & BIT(16)) && (rc & 0xfff) == alloc)
			return -EBUSY;
	}
	for (i = 0; i < LUNA_IDLE_TCONT_N; i++) {
		if (luna_idle_owned[i])
			continue;
		rc = luna_idle_install(i, alloc);
		if (!rc)
			return i;
		if (rc != -EBUSY)
			return rc;
	}
	return -ENOSPC;
}

/* The primary joins an existing allocation instead of moving its other GEMs.
 * alloc_dirty means this flow holds a reference; the ledger owns the CAM. */
static int luna_data_alloc_bind(u16 alloc)
{
	int i, qid, rc;
	u8 tcont;
	u32 qmap, own;

	if (!gpon_data_alloc_valid(alloc) ||
	    (luna_data.alloc_dirty && luna_data_tcont_alloc != alloc))
		return -EBUSY;
	i = luna_alloc_acquire(alloc);
	if (i < 0)
		return i;
	tcont = LUNA_IDLE_TCONT_FIRST + i;
	luna_data.armed.alloc = alloc;
	luna_data.armed.rides_omcc = false;
	luna_data.alloc_dirty = true;
	luna_data.tcont = tcont;
	luna_data_tcont_alloc = alloc;
	if (!luna_data.queue_dirty) {
		qid = luna_pick_queue(tcont, true);
		if (qid < 0)
			return qid;
		luna_data_qid = qid;
		luna_data.queue_dirty = true;
	}
	qid = luna_data_qid;
	own = BIT(qid % swc->tcont_queue_max);
	if (ctrl_queue)
		own |= BIT((qid + 1) % swc->tcont_queue_max);
	rc = luna_queue_drain(qid);
	if (!rc && ctrl_queue)
		rc = luna_queue_drain(qid + 1);
	if (rc)
		return rc;
	luna_queue_arm(qid);
	if (ctrl_queue)
		luna_queue_arm(qid + 1);
	qmap = pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits) | own;
	pi_packed_set(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits, qmap);
	if (!luna_queue_armed(qid) || (ctrl_queue && !luna_queue_armed(qid + 1)) ||
	    pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits) != qmap)
		return -EIO;
	return 0;
}

/* Some supported OLTs grant the data allocation through ME 262 alone.
 * An installed owner still owes that grant after the primary GEM changes. */
static bool luna_omci_alloc_known(u16 alloc)
{
	const struct omci_onu *onu;
	unsigned long flags;
	unsigned int i;
	bool known = false;

	spin_lock_irqsave(&luna_omci_lock, flags);
	onu = luna_omci.onu;
	if (onu && omci_farend_alloc_by_omci(onu))
		for (i = 0; i < onu->cap.tcont_n; i++)
			if ((onu->tcont_alloc_written & BIT(i)) && onu->tcont_alloc[i] == alloc) {
				known = true;
				break;
			}
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	return known;
}

static void luna_idle_tconts_sync(void)
{
	u16 omcc = gpon_omcc_alloc ? gpon_omcc_alloc : luna_ploam.onu_id;
	unsigned int i, w;

	for (i = 0; i < LUNA_IDLE_TCONT_N; i++) {
		u16 a = luna_idle_alloc[i];
		bool primary = luna_data.alloc_dirty &&
			       luna_data.tcont == LUNA_IDLE_TCONT_FIRST + i;

		if (luna_idle_owned[i] && (!luna_idle_ready[i] || a == omcc ||
		    (!primary && !gpon_ploam_data_alloc_known(&luna_ploam, a) &&
		     !luna_packet_requests_alloc(a) && !luna_omci_alloc_known(a))))
			luna_idle_slot_free(i);
	}
	for (w = 0; w < ARRAY_SIZE(luna_ploam.data_alloc_assigned); w++) {
		u32 bits = luna_ploam.data_alloc_assigned[w];

		while (bits) {
			u16 a = (u16)(w * 32 + __ffs(bits));
			int rc;

			bits &= bits - 1;
			if (a == omcc || luna_idle_holds(a))
				continue;
			rc = luna_alloc_acquire(a);
			if (rc == -ENOSPC) {
				pr_warn_ratelimited("luna-gpon: alloc 0x%x granted, no T-CONT available\n", a);
				return;
			}
			if (rc < 0)
				return;
		}
	}
}
