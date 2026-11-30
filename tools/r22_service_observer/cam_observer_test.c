/* SPDX-License-Identifier: GPL-2.0-only */
/* Exercise the sealed driver publication code and the companion reader. */
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include "luna_rx_binding.h"

#define DEFINE_SPINLOCK(name) unsigned int name
#define spin_lock_irqsave(lock, flags) do { (flags) = 0; assert(!(*(lock))++); } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); assert((*(lock))-- == 1); } while (0)
#define EXPORT_SYMBOL(name)
static bool ready = true;
static bool luna_gpon_receive_ready(void) { return ready; }

#define luna_gpon_rx_snapshot original_snapshot
#define luna_gpon_rx_validate original_validate
#include "luna_rx_binding.inc"
#undef luna_gpon_rx_snapshot
#undef luna_gpon_rx_validate

enum change { NONE, REUSE, REVOKE, BRIEF_GAP, GATE_CLOSED };
static enum change event;
static bool luna_test_snapshot(unsigned int slot, u64 epoch, struct luna_rx_binding *binding)
{
	if (slot == 7 && event == REUSE) {
		luna_rx_binding_set(5, 501, true);
		luna_rx_binding_set(5, 500, true);
	}
	if (event == GATE_CLOSED && slot == 8)
		ready = false;
	if (event == BRIEF_GAP)
		ready = slot != 5;
	return original_snapshot(slot, epoch, binding);
}

static bool luna_test_validate(const struct luna_rx_binding *binding)
{
	if (event == REVOKE)
		luna_rx_binding_set(binding->flow, binding->gem, false);
	return original_validate(binding);
}

#define luna_gpon_rx_snapshot luna_test_snapshot
#define luna_gpon_rx_validate luna_test_validate
#include "cam_observer.h"

int main(void)
{
	struct hg1_cam_view view;
	assert(sizeof(view) == 1288);
	assert(!hg1_cam_read(&view));
	luna_rx_binding_set(5, 500, true);
	luna_rx_binding_set(2, 261, true);
	assert(hg1_cam_read(&view) && view.epoch == 2);
	assert(view.gem[5] == 500 && view.version[5] == 1);
	assert(view.gem[2] == 261 && view.version[2] == 2 && !view.version[3]);
	luna_rx_binding_set(7, 500, true);
	assert(hg1_cam_read(&view) && view.gem[5] == view.gem[7]);
	event = REUSE;
	assert(!hg1_cam_read(&view));
	event = BRIEF_GAP;
	assert(hg1_cam_read(&view) && !view.version[5] && view.gem[7] == 500);
	event = GATE_CLOSED;
	assert(!hg1_cam_read(&view));
	ready = true;
	event = REVOKE;
	assert(!hg1_cam_read(&view));
	event = NONE;
	luna_rx_epoch = ~(u64)0;
	assert(!hg1_cam_read(&view));
	return 0;
}
