/* SPDX-License-Identifier: GPL-2.0-only */
/* Auxiliary GPON service ownership. Included by luna_gpon.c after the hardware
 * adapters are defined; the same code runs in the fault-injection laboratory.
 * The optical worker serializes owners. TX reads only the published VID map.
 * An owner is recorded before an uncertain write and forgotten only after
 * confirmed withdrawal. Ready flags never stand in for ownership. */

static bool luna_queue_armed(u8 qid)
{
	return (pi_rd(PI_PON_QID_PIR_RATE + qid * PI_QID_RATE_STRIDE) & 0x3ffff) == 0x3ffff &&
	       !(pi_rd(PI_PON_QID_CIR_RATE + qid * PI_QID_RATE_STRIDE) & 0x3ffff) &&
	       !pi_packed_get(PI_PON_WFQ_TYPE, qid, 1) &&
	       pi_packed_get(PI_PON_WFQ_WEIGHT, qid, 10) == 1;
}

static bool luna_svc_geometry_ok(unsigned int i)
{
	u8 qid = luna_svc_qid(i);

	return qid != GPON_OMCC_PHYS_QID && qid != swc->scratch_phys_qid &&
	       qid != luna_data_qid && qid != luna_data_qid + 1 && qid <= 0x7f &&
	       luna_svc_flow(i) < swc->classify_sid_num;
}

static void luna_svc_publish(const struct omci_vlan_service *svc, unsigned int n)
{
	unsigned int i, k, m = 0;

	for (k = 0; k < n; k++)
		for (i = 0; i < LUNA_IDLE_TCONT_N && m < LUNA_SVC_VIDS; i++)
			if (luna_svc_ready[i] && luna_idle_ready[i] && svc[k].alloc_known &&
			    luna_idle_alloc[i] == svc[k].alloc_id &&
			    luna_svc_gem[i] && luna_svc_gem[i] == svc[k].gem_port)
				WRITE_ONCE(luna_svc_vid_flow[m++], (u32)svc[k].vid << 8 | luna_svc_flow(i));
	while (m < LUNA_SVC_VIDS)
		WRITE_ONCE(luna_svc_vid_flow[m++], 0);
}

static int luna_svc_teardown(unsigned int i)
{
	u8 tcont = LUNA_IDLE_TCONT_FIRST + i, flow = luna_svc_flow(i), qid = luna_svc_qid(i);
	unsigned int k;
	u32 qmap;
	int rc;

	luna_svc_ready[i] = false;
	for (k = 0; k < LUNA_SVC_VIDS; k++)
		if ((READ_ONCE(luna_svc_vid_flow[k]) & 0xff) == flow)
			WRITE_ONCE(luna_svc_vid_flow[k], 0);
	if (!luna_svc_gem[i])
		return 0;
	if (!luna_svc_geometry_ok(i))
		return -EBUSY;
	/* Serialize with selection and wait for this flow's submitted CPU DMA.
	 * A pending descriptor must not outlive its GEM/queue ownership. */
	if (!luna_omci.tx_idle)
		return -ENODEV;
	rc = luna_omci.tx_idle(luna_omci.cookie, flow);
	if (rc)
		return rc;
	pi_packed_set(PI_PON_SIDVALID, flow, 1, 0);
	if (pi_packed_get(PI_PON_SIDVALID, flow, 1))
		return -EIO;
	if (!gpon_gtc_us_gem_stamp(&gpon_io, &luna_gpon_chip.gtc, flow, 0))
		return -ENODEV;
	if (gpon_rd(reg_at(luna_gpon_chip.gtc.gem_us_port_map) +
		    flow * luna_gpon_chip.gtc.gem_us_port_stride) & 0xfff)
		return -EIO;
	rc = luna_queue_drain(qid);
	if (rc)
		return rc;
	qmap = pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits);
	qmap &= ~BIT(qid % swc->tcont_queue_max);
	pi_packed_set(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits, qmap);
	if (pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits) != qmap)
		return -EIO;
	rc = luna_cam_xact(LUNA_CAM_PORT, GPON_GTC_CAM_OP_CLEAN, flow, NULL, NULL);
	if (rc)
		return rc;
	rc = gpon_ds_cam_read(flow);
	if (rc < 0 || (rc & BIT(16)))
		return rc < 0 ? rc : -EIO;
	gpon_field(GPON_GTC_DS_TRAFFIC_CFG + flow * DS_TRAFFIC_CFG_STRIDE, 4, 0, 0);
	if (gpon_rd(GPON_GTC_DS_TRAFFIC_CFG + flow * DS_TRAFFIC_CFG_STRIDE) & 0x1f)
		return -EIO;
	luna_log("service GEM %u off T-CONT %u\n", luna_svc_gem[i], tcont);
	luna_svc_gem[i] = 0;
	return 0;
}

static int luna_svc_install(unsigned int i, u16 gem)
{
	u8 tcont = LUNA_IDLE_TCONT_FIRST + i, flow = luna_svc_flow(i), qid = luna_svc_qid(i);
	unsigned int k;
	u32 qmap = BIT(qid % swc->tcont_queue_max);
	int rc;

	if (!luna_idle_ready[i] || !luna_idle_owned[i] || !gem || gem > 0xfff)
		return -EINVAL;
	if (luna_svc_gem[i] || (luna_data.gem_dirty && luna_data.armed.gem == gem) ||
	    !luna_svc_geometry_ok(i) ||
	    pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits))
		return -EBUSY;
	/* A GEM moving to another allocation must wait for its previous owner,
	 * including an owner whose CAM transaction did not complete. */
	for (k = 0; k < LUNA_IDLE_TCONT_N; k++)
		if (k != i && luna_svc_gem[k] == gem)
			return -EBUSY;
	luna_svc_ready[i] = false;
	luna_svc_gem[i] = gem;
	rc = luna_queue_drain(qid);
	if (rc)
		return rc;
	luna_queue_arm(qid);
	pi_packed_set(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits, qmap);
	if (!luna_queue_armed(qid) ||
	    pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits) != qmap)
		return -EIO;
	if (!gpon_gtc_us_gem_stamp(&gpon_io, &luna_gpon_chip.gtc, flow, gpon_gem_us_port_id(gem)))
		return -ENODEV;
	if ((gpon_rd(reg_at(luna_gpon_chip.gtc.gem_us_port_map) +
		     flow * luna_gpon_chip.gtc.gem_us_port_stride) & 0xfff) != gem)
		return -EIO;
	rc = luna_port_cam_write(flow, gem);
	if (rc)
		return rc;
	rc = gpon_ds_cam_read(flow);
	if (rc < 0 || !(rc & BIT(16)) || (rc & 0xfff) != gem)
		return rc < 0 ? rc : -EIO;
	gpon_wr(GPON_GTC_DS_TRAFFIC_CFG + flow * DS_TRAFFIC_CFG_STRIDE, 0x2);
	pi_packed_set(PI_PON_SID2QID, flow, 7, qid);
	pi_packed_set(PI_PON_SID_Q_MAP_DS, flow, 2, 0);
	if ((gpon_rd(GPON_GTC_DS_TRAFFIC_CFG + flow * DS_TRAFFIC_CFG_STRIDE) & 0x1f) != 0x2 ||
	    pi_packed_get(PI_PON_SID2QID, flow, 7) != qid ||
	    pi_packed_get(PI_PON_SID_Q_MAP_DS, flow, 2))
		return -EIO;
	pi_packed_set(PI_PON_SIDVALID, flow, 1, 1);
	if (relatch_us)
		luna_us_classify_edge();
	if (pi_packed_get(PI_PON_SIDVALID, flow, 1) != 1)
		return -EIO;
	luna_svc_ready[i] = true;
	luna_log("service GEM %u on T-CONT %u (alloc 0x%x) flow %u queue %u\n",
		 gem, tcont, luna_idle_alloc[i], flow, qid);
	return 0;
}

static void luna_services_sync(const struct omci_vlan_service *svc, unsigned int n)
{
	unsigned int i, k;

	for (i = 0; i < LUNA_IDLE_TCONT_N; i++) {
		u16 want = 0;
		int rc;

		for (k = 0; k < n && luna_idle_ready[i] && !want; k++)
			if (svc[k].alloc_known && svc[k].alloc_id == luna_idle_alloc[i])
				want = svc[k].gem_port;
		if (luna_svc_gem[i] == want && (!want || luna_svc_ready[i]))
			continue;
		rc = luna_svc_teardown(i);
		if (!rc && want)
			rc = luna_svc_install(i, want);
		if (rc && rc != -EAGAIN)
			pr_warn_ratelimited("luna-gpon: service GEM %u on T-CONT %u failed (%d); owner retained\n",
					    want, LUNA_IDLE_TCONT_FIRST + i, rc);
	}
	luna_svc_publish(svc, n);
}

static int luna_svc_release_gem(u16 gem)
{
	unsigned int i;
	int rc;

	for (i = 0; i < LUNA_IDLE_TCONT_N; i++)
		if (gem && luna_svc_gem[i] == gem) {
			rc = luna_svc_teardown(i);
			if (rc)
				return rc;
		}
	return 0;
}

static int luna_idle_slot_free(unsigned int i)
{
	u8 tcont = LUNA_IDLE_TCONT_FIRST + i;
	int rc;

	luna_idle_ready[i] = false;
	rc = luna_svc_teardown(i);
	if (rc || !luna_idle_owned[i])
		return rc;
	/* Another queue is not ours to strand by deleting its allocation. */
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

	for (i = 0; i < LUNA_IDLE_TCONT_N; i++) {
		rc = luna_idle_slot_free(i);
		if (rc)
			return rc;
	}
	return 0;
}

static int luna_idle_release(u16 alloc)
{
	unsigned int i;
	int rc;

	for (i = 0; i < LUNA_IDLE_TCONT_N; i++)
		if (luna_idle_owned[i] && luna_idle_alloc[i] == alloc) {
			rc = luna_idle_slot_free(i);
			if (rc)
				return rc;
		}
	return 0;
}

static bool luna_idle_holds(u16 alloc)
{
	unsigned int i;

	for (i = 0; i < LUNA_IDLE_TCONT_N; i++)
		if (luna_idle_owned[i] && luna_idle_alloc[i] == alloc)
			return true;
	return false;
}

static int luna_idle_install(unsigned int i, u16 alloc)
{
	u8 tcont = LUNA_IDLE_TCONT_FIRST + i;
	int rc;

	if (!gpon_data_alloc_valid(alloc) || luna_idle_owned[i] || luna_svc_gem[i] ||
	    pi_packed_get(PI_PON_SCH_QMAP, tcont, swc->sch_qmap_bits))
		return -EBUSY;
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

static void luna_idle_tconts_sync(void)
{
	u16 omcc = gpon_omcc_alloc ? gpon_omcc_alloc : luna_ploam.onu_id;
	unsigned int i, w;

	for (i = 0; i < LUNA_IDLE_TCONT_N; i++) {
		u16 a = luna_idle_alloc[i];

		if (luna_idle_owned[i] && (!luna_idle_ready[i] || a == omcc ||
			  (luna_data.alloc_dirty && a == luna_data_tcont_alloc) ||
			  !gpon_ploam_data_alloc_known(&luna_ploam, a)))
			luna_idle_slot_free(i);
	}
	for (w = 0; w < ARRAY_SIZE(luna_ploam.data_alloc_assigned); w++) {
		u32 bits = luna_ploam.data_alloc_assigned[w];

		while (bits) {
			u16 a = (u16)(w * 32 + __ffs(bits));

			bits &= bits - 1;
			if (a == omcc || (luna_data.alloc_dirty && a == luna_data_tcont_alloc) ||
			    luna_idle_holds(a))
				continue;
			for (i = 0; i < LUNA_IDLE_TCONT_N && luna_idle_owned[i]; i++)
				;
			if (i == LUNA_IDLE_TCONT_N) {
				pr_warn_ratelimited("luna-gpon: alloc 0x%x granted, no idle T-CONT left to answer it\n", a);
				return;
			}
			if (luna_idle_install(i, a))
				return;
		}
	}
}
