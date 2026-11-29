/* SPDX-License-Identifier: GPL-2.0-only */
/* The FSM owns CAM writes. This short lock publishes their confirmed identity
 * to NIC readers without exposing mutable crypto or allocation records. No
 * MMIO or NIC callback runs under it. */
static DEFINE_SPINLOCK(luna_rx_binding_lock);
static u64 luna_rx_epoch;
static u64 luna_rx_version[LUNA_RX_BINDING_FLOWS];
static u16 luna_rx_gem[LUNA_RX_BINDING_FLOWS];
static bool luna_rx_valid[LUNA_RX_BINDING_FLOWS];

static void luna_rx_binding_set(unsigned int flow, u16 gem, bool valid)
{
	unsigned long flags;

	if (flow >= LUNA_RX_BINDING_FLOWS)
		return;
	spin_lock_irqsave(&luna_rx_binding_lock, flags);
	luna_rx_valid[flow] = false;
	/* Never let a wrapped version make a retained snapshot current again. */
	if (luna_rx_epoch != ~(u64)0) {
		luna_rx_version[flow] = ++luna_rx_epoch;
		luna_rx_gem[flow] = gem;
		luna_rx_valid[flow] = valid && gem < 4096;
	}
	spin_unlock_irqrestore(&luna_rx_binding_lock, flags);
}

u64 luna_gpon_rx_observe(void)
{
	unsigned long flags;
	u64 observed;

	spin_lock_irqsave(&luna_rx_binding_lock, flags);
	observed = luna_rx_epoch;
	spin_unlock_irqrestore(&luna_rx_binding_lock, flags);
	return observed;
}
EXPORT_SYMBOL(luna_gpon_rx_observe);

bool luna_gpon_rx_snapshot(unsigned int flow, u64 observed,
			  struct luna_rx_binding *binding)
{
	unsigned long flags;
	bool valid;

	if (!binding || flow >= LUNA_RX_BINDING_FLOWS)
		return false;
	spin_lock_irqsave(&luna_rx_binding_lock, flags);
	valid = luna_rx_valid[flow] && luna_gpon_receive_ready() &&
		luna_rx_version[flow] <= observed && observed <= luna_rx_epoch;
	if (valid) {
		binding->version = luna_rx_version[flow];
		binding->gem = luna_rx_gem[flow];
		binding->flow = flow;
	}
	spin_unlock_irqrestore(&luna_rx_binding_lock, flags);
	return valid;
}
EXPORT_SYMBOL(luna_gpon_rx_snapshot);

bool luna_gpon_rx_validate(const struct luna_rx_binding *binding)
{
	unsigned long flags;
	bool valid;

	if (!binding || binding->flow >= LUNA_RX_BINDING_FLOWS)
		return false;
	spin_lock_irqsave(&luna_rx_binding_lock, flags);
	valid = luna_rx_valid[binding->flow] && luna_gpon_receive_ready() &&
		luna_rx_version[binding->flow] == binding->version &&
		luna_rx_gem[binding->flow] == binding->gem;
	spin_unlock_irqrestore(&luna_rx_binding_lock, flags);
	return valid;
}
EXPORT_SYMBOL(luna_gpon_rx_validate);

/* One publication epoch for all slots, including duplicate GEM assignments
 * during reconfiguration. This samples cached Ethernet CAM readbacks only. */
struct luna_rx_cam_view {
	u64 epoch;
	u16 gem[LUNA_RX_BINDING_FLOWS];
	bool ready;
};

static inline void luna_rx_cam_snapshot(struct luna_rx_cam_view *view)
{
	unsigned long flags;
	unsigned int i;

	spin_lock_irqsave(&luna_rx_binding_lock, flags);
	view->epoch = luna_rx_epoch;
	view->ready = luna_rx_epoch != ~(u64)0 && luna_gpon_receive_ready();
	for (i = 0; i < LUNA_RX_BINDING_FLOWS; i++)
		view->gem[i] = view->ready && luna_rx_valid[i] ?
			luna_rx_gem[i] : 0xffff;
	spin_unlock_irqrestore(&luna_rx_binding_lock, flags);
}
