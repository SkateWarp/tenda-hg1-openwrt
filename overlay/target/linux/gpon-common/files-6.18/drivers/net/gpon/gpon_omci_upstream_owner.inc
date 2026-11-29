/* SPDX-License-Identifier: GPL-2.0-only */
/* A listed VID may select an upstream data owner only on the directly
 * connected, bidirectional GEM path. Never borrow the first data CTP. */
bool omci_explicit_upstream(const struct omci_onu *o, u16 vid, u16 omcc,
			    u16 mcast, struct omci_upstream_binding *result)
{
	struct omci_upstream_binding found = {};
	bool matched = false;
	unsigned int i, j;

	if (!o || !result || !vid || vid >= 4095)
		return false;
	for (i = 0; i < OMCI_STORE_MAX; i++) {
		const struct omci_me_inst *f = &o->store[i], *ctp;
		struct omci_upstream_binding next;

		if (!f->used || f->class_id != OMCI_ME_VLAN_TAG_FILTER)
			continue;
		if (f->blen < 26 || f->body[25] > 12)
			return false;
		for (j = 0; j < f->body[25]; j++)
			if (omci_filter_vid(f, j) == vid)
				break;
		if (j == f->body[25])
			continue;
		/* Only the explicit VID list of the qualified 0x10 profile.
		 * Other filter actions and p-bit mappers need separate proof. */
		if (f->body[24] != 0x10 || !omci_filter_ctp(o, f, &next.ctp))
			return false;
		ctp = omci_store_get(o, OMCI_ME_GEM_CTP, next.ctp);
		if (!ctp || omci_dgem_classify(ctp->body, ctp->blen, omcc, mcast,
					      &next.gem) != OMCI_DGEM_YES ||
		    !omci_ctp_alloc(o, ctp, &next.alloc))
			return false;
		if (matched && (next.ctp != found.ctp || next.gem != found.gem ||
				next.alloc != found.alloc))
			return false;
		found = next;
		matched = true;
	}
	if (!matched)
		return false;
	/* The allocator is keyed by the wire GEM, not the CTP instance. */
	for (i = 0; i < OMCI_STORE_MAX; i++) {
		const struct omci_me_inst *e = &o->store[i];

		if (e->used && e->class_id == OMCI_ME_GEM_CTP && e->inst != found.ctp &&
		    e->blen >= 2 && (((u16)e->body[0] << 8 | e->body[1]) & OMCI_VID_MASK) == found.gem)
			return false;
	}
	*result = found;
	return true;
}
