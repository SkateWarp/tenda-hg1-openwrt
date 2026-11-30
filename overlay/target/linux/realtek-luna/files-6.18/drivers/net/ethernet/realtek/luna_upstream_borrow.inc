/* SPDX-License-Identifier: GPL-2.0-only */
int luna_gpon_upstream_reserve(void *cookie, u16 vid, struct luna_upstream_lease *out)
{
	struct luna_upstream_owner owner;
	struct luna_upstream_lease next = { .vid = vid };
	unsigned long flags;
	int rc = -ENODEV;

	if (!cookie || !out || !vid || vid >= 4095)
		return -EINVAL;
	mutex_lock(&bosa_lock);
	if (luna_stopping || luna_nic_reset_pending)
		goto unlock;
	spin_lock_bh(&luna_fsm_lock);
	spin_lock_irqsave(&luna_omci_lock, flags);
	if (cookie == luna_omci.cookie && luna_omci.offload && luna_omci.offload->block_atomic &&
	    luna_upstream_owner_locked(vid, &owner)) {
		next.gem = owner.gem;
		next.alloc = owner.alloc;
		next.flow = owner.flow;
		next.qid = owner.qid;
		rc = luna_lease_claim(cookie, &next);
	}
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	spin_unlock_bh(&luna_fsm_lock);
unlock:
	mutex_unlock(&bosa_lock);
	if (!rc)
		*out = next;
	return rc;
}
EXPORT_SYMBOL_GPL(luna_gpon_upstream_reserve);

int luna_gpon_upstream_release(void *cookie, const struct luna_upstream_lease *s)
{
	unsigned long flags;
	bool held;
	int rc = -ESTALE;

	if (!cookie || !s)
		return -EINVAL;
	mutex_lock(&bosa_lock);
	spin_lock_bh(&luna_fsm_lock);
	spin_lock_irqsave(&luna_lease_lock, flags);
	held = cookie == luna_omci.cookie && luna_lease_matches(cookie, s);
	if (held)
		WRITE_ONCE(luna_lease_retiring, true);
	else if (cookie == luna_omci.cookie && cookie == luna_last_cookie &&
		 luna_lease_equal(s, &luna_last_retired))
		rc = 0;
	spin_unlock_irqrestore(&luna_lease_lock, flags);
	if (held)
		rc = luna_data_offload_quiesce(false);
	spin_unlock_bh(&luna_fsm_lock);
	mutex_unlock(&bosa_lock);
	return rc;
}
EXPORT_SYMBOL_GPL(luna_gpon_upstream_release);
