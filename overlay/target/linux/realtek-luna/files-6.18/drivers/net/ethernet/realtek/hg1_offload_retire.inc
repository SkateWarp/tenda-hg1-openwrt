/* SPDX-License-Identifier: GPL-2.0-only */
/* The GPON timer requests closure without taking a sleeping table lock.
 * Resources remain owned until the worker acknowledges every producer. */
static void rtl9602c_offload_retire_work(struct work_struct *work)
{
	struct rtl9602c_eth *ep = container_of(work, struct rtl9602c_eth, offload_retire_work);
	unsigned long flags;
	int rc = 0, err;

	spin_lock_irqsave(&ep->offload_retire_lock, flags);
	if (!ep->offload_managed || ep->offload_stopping ||
	    !READ_ONCE(ep->l34.inhibited) || ep->offload_closed) {
		spin_unlock_irqrestore(&ep->offload_retire_lock, flags);
		return;
	}
	spin_unlock_irqrestore(&ep->offload_retire_lock, flags);
	if (ep->l34.ready) {
#ifdef CONFIG_GPON_FLOW_OFFLOAD
		mutex_lock(&rtl9602c_l34_tc_mutex);
		rc = rtl9602c_ipmc_quiesce(ep);
		if (ep->fo) {
			err = gpon_flow_offload_flush(ep->fo);
			if (!rc)
				rc = err;
		}
#endif
		/* Disable lookup even if an entry could not be deleted. Its owner
		 * remains available for cleanup; an error never acknowledges idle. */
		err = rtl9602c_l34_quiesce(&ep->l34);
		if (!rc)
			rc = err;
#ifdef CONFIG_GPON_FLOW_OFFLOAD
		mutex_unlock(&rtl9602c_l34_tc_mutex);
#endif
	}
	spin_lock_irqsave(&ep->offload_retire_lock, flags);
	ep->offload_error = rc;
	ep->offload_closed = !rc;
	spin_unlock_irqrestore(&ep->offload_retire_lock, flags);
}

/* Caller holds offload_retire_lock, then the short master-bit lock. Full
 * cleanup still requires TC/table exclusion in the process worker. */
static int rtl9602c_offload_gate_locked(struct rtl9602c_eth *ep, bool fresh)
{
	int rc;

	if (!READ_ONCE(ep->l34.inhibited) || fresh) {
		ep->offload_closed = false;
		ep->offload_error = -EAGAIN;
	}
	rc = rtl9602c_l34_inhibit(&ep->l34);
	if (rc) {
		ep->offload_closed = false;
		ep->offload_error = rc;
	}
	if (!ep->offload_closed)
		schedule_work(&ep->offload_retire_work);
	return rc;
}

static int rtl9602c_offload_block_atomic(void *cookie)
{
	struct rtl9602c_eth *ep = cookie;
	unsigned long flags;
	int rc;

	if (!ep->offload_managed)
		return 0;
	spin_lock_irqsave(&ep->offload_retire_lock, flags);
	rc = ep->offload_stopping ? -ENODEV : rtl9602c_offload_gate_locked(ep, false);
#if RTL9602C_IPMC_SUPPORTED
	/* An L2 multicast LUT entry is not covered by the L34 master bit.
	 * This optional build must await its full worker acknowledgement. */
	if (!rc && !ep->offload_closed)
		rc = ep->offload_error ?: -EAGAIN;
#endif
	spin_unlock_irqrestore(&ep->offload_retire_lock, flags);
	return rc;
}

static int rtl9602c_offload_quiesce(void *cookie, bool wait)
{
	struct rtl9602c_eth *ep = cookie;
	unsigned long flags;
	int rc;

	if (!ep->offload_managed)
		return 0;
	spin_lock_irqsave(&ep->offload_retire_lock, flags);
	if (ep->offload_stopping) {
		rc = -ENODEV;
	} else {
		/* Reset callers need a fresh acknowledgement. Atomic callers
		 * already close master lookup before the worker can run. */
		rtl9602c_offload_gate_locked(ep, wait);
		rc = ep->offload_closed ? 0 : ep->offload_error ?: -EAGAIN;
	}
	spin_unlock_irqrestore(&ep->offload_retire_lock, flags);
	if (wait && rc != -ENODEV) {
		flush_work(&ep->offload_retire_work);
		spin_lock_irqsave(&ep->offload_retire_lock, flags);
		rc = ep->offload_closed ? 0 : ep->offload_error ?: -EAGAIN;
		spin_unlock_irqrestore(&ep->offload_retire_lock, flags);
	}
	return rc;
}

static void rtl9602c_offload_resume(void *cookie)
{
	struct rtl9602c_eth *ep = cookie;
	unsigned long flags;

	if (!ep->offload_managed || !hg1_l34_ingress_isolated())
		return;
	spin_lock_irqsave(&ep->offload_retire_lock, flags);
	if (!ep->offload_stopping && READ_ONCE(ep->l34.inhibited)) {
		if (ep->offload_closed) {
			ep->offload_closed = false;
			ep->offload_error = 0;
			rtl9602c_l34_allow(&ep->l34);
		} else {
			/* First admission also requires an empty, disabled engine. */
			schedule_work(&ep->offload_retire_work);
		}
	}
	spin_unlock_irqrestore(&ep->offload_retire_lock, flags);
}

static const struct luna_offload_ops rtl9602c_offload_ops = {
	.quiesce = rtl9602c_offload_quiesce,
	.resume = rtl9602c_offload_resume,
	.block_atomic = rtl9602c_offload_block_atomic,
};

static void rtl9602c_offload_retire_stop(void *cookie)
{
	struct rtl9602c_eth *ep = cookie;
	unsigned long flags;
	int rc = rtl9602c_offload_quiesce(ep, true);

	spin_lock_irqsave(&ep->offload_retire_lock, flags);
	ep->offload_stopping = true;
	spin_unlock_irqrestore(&ep->offload_retire_lock, flags);
	cancel_work_sync(&ep->offload_retire_work);
	if (rc)
		dev_warn(ep->dev, "offload cleanup incomplete at detach (%d)\n", rc);
}
