/* SPDX-License-Identifier: GPL-2.0-only */
/* One hardware WAN slot, borrowed by the attached NIC. Only a full
 * producer-cleanup acknowledgement releases it. Never reset the sequence
 * on attach or detach. An orphan cannot be acknowledged by its successor. */
static bool luna_packet_managed(void);
static DEFINE_SPINLOCK(luna_lease_lock);
static struct luna_upstream_lease luna_lease;
static void *luna_lease_cookie;
static bool luna_lease_retiring;
static struct luna_upstream_lease luna_last_retired;
static void *luna_last_cookie;

static bool luna_lease_read(struct luna_upstream_lease *s)
{
	unsigned long flags;
	bool borrowed;

	if (!READ_ONCE(luna_lease_cookie))
		return false;
	spin_lock_irqsave(&luna_lease_lock, flags);
	borrowed = luna_lease_cookie != NULL;
	if (borrowed && s)
		*s = luna_lease;
	spin_unlock_irqrestore(&luna_lease_lock, flags);
	return borrowed;
}

static bool luna_lease_equal(const struct luna_upstream_lease *a, const struct luna_upstream_lease *b)
{
	return a && a->version && a->version == b->version && a->vid == b->vid &&
		a->gem == b->gem && a->alloc == b->alloc && a->flow == b->flow && a->qid == b->qid;
}

static bool luna_lease_matches(void *cookie, const struct luna_upstream_lease *s)
{
	return cookie && cookie == luna_lease_cookie && luna_lease_equal(s, &luna_lease);
}

static u64 luna_lease_revoke(void *cookie)
{
	unsigned long flags;
	u64 pending = 0;

	spin_lock_irqsave(&luna_lease_lock, flags);
	if (cookie && luna_lease_cookie == cookie) {
		WRITE_ONCE(luna_lease_retiring, true);
		pending = luna_lease.version;
	}
	spin_unlock_irqrestore(&luna_lease_lock, flags);
	return pending;
}

static void luna_lease_ack(void *cookie, u64 version)
{
	unsigned long flags;

	spin_lock_irqsave(&luna_lease_lock, flags);
	if (version && luna_lease_retiring && cookie == luna_lease_cookie &&
	    version == luna_lease.version) {
		luna_last_retired = luna_lease;
		luna_last_cookie = cookie;
		WRITE_ONCE(luna_lease_cookie, NULL);
		WRITE_ONCE(luna_lease_retiring, false);
	}
	spin_unlock_irqrestore(&luna_lease_lock, flags);
}

static void luna_lease_detach(void *cookie)
{
	unsigned long flags;

	spin_lock_irqsave(&luna_lease_lock, flags);
	if (cookie && cookie == luna_last_cookie)
		luna_last_cookie = NULL;
	if (cookie && cookie == luna_lease_cookie) {
		/* Even a later attachment at the same address cannot prove that
		 * this NIC's hardware and already-submitted packets are idle. */
		WRITE_ONCE(luna_lease_cookie, NULL);
		WRITE_ONCE(luna_lease_retiring, true);
		luna_lease.version = ~(u64)0;
	}
	spin_unlock_irqrestore(&luna_lease_lock, flags);
}

static int luna_lease_claim(void *cookie, struct luna_upstream_lease *s)
{
	unsigned long flags;
	int rc = 0;

	spin_lock_irqsave(&luna_lease_lock, flags);
	if (!cookie)
		rc = -ENODEV;
	else if (luna_lease.version == ~(u64)0)
		rc = -EOVERFLOW;
	else if (luna_lease_cookie || luna_lease_retiring)
		rc = -EBUSY;
	else {
		s->version = luna_lease.version + 1;
		luna_lease = *s;
		WRITE_ONCE(luna_lease_cookie, cookie);
	}
	spin_unlock_irqrestore(&luna_lease_lock, flags);
	return rc;
}

int luna_gpon_upstream_use(void *cookie, const struct luna_upstream_lease *s,
			  int (*use)(void *, const struct luna_upstream_lease *))
{
	unsigned long flags;
	int rc = -ESTALE;

	spin_lock_irqsave(&luna_lease_lock, flags);
	if (!luna_lease_retiring && luna_lease_matches(cookie, s) &&
	    luna_gpon_data_ready() && !luna_packet_managed() && use)
		rc = use(cookie, &luna_lease);
	spin_unlock_irqrestore(&luna_lease_lock, flags);
	return rc;
}
EXPORT_SYMBOL_GPL(luna_gpon_upstream_use);

/* Treat unknown message types as potentially mutating while a lease exists.
 * Common polling reads cannot change the future egress assignment. */
static bool luna_lease_model_write(u8 type)
{
	switch (type & 0x1f) {
	case OMCI_MT_GET:
	case OMCI_MT_GET_NEXT:
	case OMCI_MT_GET_ALL_ALARMS:
	case OMCI_MT_GET_ALL_ALRM_NX:
	case OMCI_MT_MIB_UPLOAD:
	case OMCI_MT_MIB_UPLOAD_NX:
		return false;
	default:
		return true;
	}
}
