/* SPDX-License-Identifier: GPL-2.0-only */
/* Only positive bindings are meaningful. The external API checks readiness
 * per slot, so absence cannot exclude a binding across a transient gate. */
struct hg1_cam_view {
	u64 epoch;
	u64 version[LUNA_RX_BINDING_FLOWS];
	u16 gem[LUNA_RX_BINDING_FLOWS];
};

static bool hg1_cam_read(struct hg1_cam_view *view)
{
	struct luna_rx_binding binding;
	unsigned int i;

	memset(view, 0, sizeof(*view));
	view->epoch = luna_gpon_rx_observe();
	if (!view->epoch || view->epoch == ~(u64)0 || !luna_gpon_receive_ready())
		return false;
	for (i = 0; i < LUNA_RX_BINDING_FLOWS; i++) {
		if (!luna_gpon_rx_snapshot(i, view->epoch, &binding))
			continue;
		if (binding.flow != i || binding.gem >= 4096 || !binding.version ||
		    binding.version > view->epoch || !luna_gpon_rx_validate(&binding))
			return false;
		view->version[i] = binding.version;
		view->gem[i] = binding.gem;
	}
	return luna_gpon_receive_ready() && view->epoch == luna_gpon_rx_observe();
}
