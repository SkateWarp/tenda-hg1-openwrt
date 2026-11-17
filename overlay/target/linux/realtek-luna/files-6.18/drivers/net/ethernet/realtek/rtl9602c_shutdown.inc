/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The GPON owner closes its upstream path before device_shutdown reaches us.
 * Calling it here as well covers a direct driver shutdown and is idempotent.
 * Do not hold RTNL, bosa_lock or a NIC spinlock across this function. */
static void rtl9602c_eth_shutdown_ep(struct rtl9602c_eth *ep)
{
	unsigned long flags;
	bool armed;
	int ret;

	mutex_lock(&ep->shutdown_lock);
	if (ep->shutdown_done)
		goto out;
	ret = rtl9602c_nic_shutdown_pon();
	if (ret)
		dev_warn(ep->dev, "optical shutdown incomplete (%d); keeping producers closed\n", ret);

	/* No new startup or recovery can cross the GPON terminal reset gate.
	 * A transaction already holding bosa_lock finished before the call above. */
	spin_lock_irqsave(&ep->tx_lock, flags);
	ep->terminal = true;
	ep->closing = true;
	spin_unlock_irqrestore(&ep->tx_lock, flags);
	netif_tx_disable(ep->ndev);
	netif_carrier_off(ep->ndev);
	if (ep->wan_ndev) {
		netif_tx_disable(ep->wan_ndev);
		netif_carrier_off(ep->wan_ndev);
	}
	luna_loop_shutdown(ep->loop);
	disable_work_sync(&ep->recover_work);
	rtl9602c_offload_retire_stop(ep);
#ifdef CONFIG_GPON_FLOW_OFFLOAD
	/* A non-NULL handle owns an initialized notifier worker. Devm still
	 * owns notifier unregistration; disabling also rejects late enqueues. */
	if (ep->fo)
		disable_work_sync(&ep->l34_retire_work);
#endif
	/* hw_up is published only after NAPI, request_irq/fallback and timer
	 * initialization. An unused platform IRQ number proves no ownership. */
	if (ep->hw_up) {
		timer_shutdown_sync(&ep->poll_timer);
		armed = !ep->in_recovery && !ep->recovery_error;
		if (armed) {
			/* Close the same leaf lock used by the NAPI completion tail. */
			spin_lock_irqsave(&ep->tx_lock, flags);
			rtl9602c_hw_stop(ep);
			spin_unlock_irqrestore(&ep->tx_lock, flags);
			if (ep->irq > 0)
				disable_irq(ep->irq);
			napi_disable(&ep->napi);
		}
		/* Failed recovery already disabled NAPI/IRQ; no second disable or
		 * MMIO to a block whose reset never acknowledged completion. */
		if (ep->irq > 0) {
			free_irq(ep->irq, ep);
			ep->irq = -1;
		}
	}
	/* The stop sequence is not a DMA completion acknowledgement. Retain
	 * every ring, skb and mapping through the final machine restart. */
	ep->shutdown_done = true;
	dev_info(ep->dev, "terminal shutdown complete; DMA buffers retained\n");
out:
	mutex_unlock(&ep->shutdown_lock);
}

static void rtl9602c_eth_shutdown(struct platform_device *pdev)
{
	struct net_device *ndev = platform_get_drvdata(pdev);

	if (ndev)
		rtl9602c_eth_shutdown_ep(netdev_priv(ndev));
}
