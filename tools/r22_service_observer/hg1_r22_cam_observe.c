// SPDX-License-Identifier: GPL-2.0-only
/* Optional RAM reader for the public binding ABI in the sealed HG1 driver. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/random.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include "luna_rx_binding.h"
#include "luna_gpon_nic.h"
#include "cam_observer.h"

static struct proc_dir_entry *entry;
static u64 instance;

static int hg1_cam_show(struct seq_file *s, void *unused)
{
	struct hg1_cam_view *view;
	unsigned int i;
	bool first = true;

	view = kmalloc(sizeof(*view), GFP_KERNEL);
	if (!view)
		return -ENOMEM;
	if (!hg1_cam_read(view)) {
		kfree(view);
		return -EAGAIN;
	}
	seq_printf(s, "{\"schema\":1,\"observer_instance\":\"%016llx\","
		   "\"cam_epoch\":\"%016llx\",\"positive_bindings\":[",
		   (unsigned long long)instance, (unsigned long long)view->epoch);
	for (i = 0; i < LUNA_RX_BINDING_FLOWS; i++) {
		if (!view->version[i])
			continue;
		seq_printf(s, "%s{\"flow\":%u,\"gem\":%u,\"version\":\"%016llx\"}",
			   first ? "" : ",", i, view->gem[i],
			   (unsigned long long)view->version[i]);
		first = false;
	}
	seq_puts(s, "]}\n");
	kfree(view);
	return 0;
}

static int __init hg1_cam_init(void)
{
	if (!of_machine_is_compatible("tenda,hg1"))
		return -ENODEV;
	if (!rng_is_initialized())
		return -EAGAIN;
	instance = get_random_u64();
	if (!instance)
		return -EAGAIN;
	entry = proc_create_single("hg1_r22_cam", 0400, NULL, hg1_cam_show);
	return entry ? 0 : -ENOMEM;
}

static void __exit hg1_cam_exit(void)
{
	proc_remove(entry);
}
module_init(hg1_cam_init);
module_exit(hg1_cam_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Read confirmed GPON receive bindings through the HG1 r22 module ABI");
