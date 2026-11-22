/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The RTL9602C keeps the upstream queue's CIR and PIR in two independent
 * 18-bit configuration fields. The FSM serializes changes to queue owners.
 * A live rate can be read without stopping the queue. */
static int luna_hg1_meter_rates(u8 qid, u32 cir, u32 pir)
{
	u32 cir_reg = PI_PON_QID_CIR_RATE + qid * PI_QID_RATE_STRIDE;
	u32 pir_reg = PI_PON_QID_PIR_RATE + qid * PI_QID_RATE_STRIDE;
	u32 old_cir = pi_rd(cir_reg) & LUNA_QID_RATE_MAX;
	u32 old_pir = pi_rd(pir_reg) & LUNA_QID_RATE_MAX;
	u32 seen_cir, seen_pir;

	if (old_cir == cir && old_pir == pir)
		return 0;
	if (old_cir != cir)
		pi_field(cir_reg, 17, 0, cir);
	if (old_pir != pir)
		pi_field(pir_reg, 17, 0, pir);
	seen_cir = pi_rd(cir_reg) & LUNA_QID_RATE_MAX;
	seen_pir = pi_rd(pir_reg) & LUNA_QID_RATE_MAX;
	if (seen_cir == cir && seen_pir == pir)
		return 0;

	/* Preserve the previous pair where possible. An incomplete restoration
	 * still fails this poll; the next poll reads both fields afresh. */
	if (seen_cir != old_cir)
		pi_field(cir_reg, 17, 0, old_cir);
	if (seen_pir != old_pir)
		pi_field(pir_reg, 17, 0, old_pir);
	return -EIO;
}

/* Manual mode can bind the primary data GEM without a legacy VLAN filter.
 * Copy its descriptor under the OMCI lock into the caller's spare meter
 * slot. The resource lookup also handles local descriptor overrides. */
static bool luna_hg1_append_primary_meter(struct omci_onu *onu,
					 const struct omci_data_binding *binding,
					 struct omci_vlan_service *services,
					 unsigned int count)
{
	struct omci_service_route route = {
		.ctp_inst = binding->gem_inst,
		.gem_port = binding->gem_port,
		.alloc_id = binding->alloc_id,
		.flags = OMCI_SERVICE_ALLOC_KNOWN,
	};
	unsigned int i;

	if (!binding->gem_present || !binding->alloc_known)
		return false;
	for (i = 0; i < count; i++)
		if (services[i].gem_port == route.gem_port)
			return false;
	omci_service_resource(onu, &route, &services[count]);
	return true;
}

/* Reconciliation can retire or replace the primary after the MIB snapshot.
 * Never let this entry fall through to an auxiliary owner of the same GEM. */
static unsigned int luna_hg1_meter_count(const struct omci_vlan_service *services,
					 unsigned int count, bool primary,
					 bool alloc_known)
{
	if (!primary || !alloc_known || !luna_data.armed.installed)
		return count;
	if (luna_data.armed.gem == services[count].gem_port &&
	    gpon_data_gem_port == services[count].gem_port &&
	    luna_data.armed.alloc == services[count].alloc_id)
		return count + 1;
	return count;
}
