// SPDX-License-Identifier: GPL-2.0-only
#include <linux/etherdevice.h>
#include <linux/inetdevice.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <net/net_namespace.h>
#include "gpon_edge.h"
#include "registers.inc"

/* Model the switch only. Linux delivers the real interface notices and
 * runs the production adapter's actual work item in the Malta guest.
 */
struct rtl9602c_l34 {
	bool ready, engine_on, provisioned, retiring;
	struct mutex lock;
	struct gpon_edge edge;
};
struct rtl9602c_eth {
	struct rtl9602c_l34 l34;
	struct notifier_block l34_addr_nb, l34_dev_nb;
	struct work_struct l34_retire_work;
	struct net_device *ndev, *wan_ndev;
	struct device *dev;
	void *fo;
};
static struct rtl9602c_eth ep;
static DEFINE_MUTEX(rtl9602c_l34_tc_mutex);
static struct proc_dir_entry *proc;
static bool watching;
static bool fail_delete = true;
static u32 cfg;
static unsigned int owners, deletion_attempts, row_writes, ordering_errors;
module_param(fail_delete, bool, 0600);

static u32 l34_rd(struct rtl9602c_l34 *l, u32 off)
{
	lockdep_assert_held(&l->lock);
	WARN_ON_ONCE(off != L34_GLB_CFG);
	return cfg;
}

static void l34_wr(struct rtl9602c_l34 *l, u32 off, u32 value)
{
	lockdep_assert_held(&l->lock);
	WARN_ON_ONCE(off != L34_GLB_CFG);
	cfg = value;
}

static bool l34_has_owners(struct rtl9602c_l34 *l) { return owners != 0; }
static int l34_sweep_orphans(struct rtl9602c_l34 *l, unsigned int *swept)
{
	*swept = 0;
	return 0;
}
static void l34_owner_counts(struct rtl9602c_l34 *l, unsigned int *neigh,
			     unsigned int *out, unsigned int *in)
{
	*neigh = 0;
	*out = *in = owners;
}
static int l34_tbl_write(struct rtl9602c_l34 *l, enum l34_tbl table, u16 index,
			 u32 *words, unsigned int count)
{
	lockdep_assert_held(&l->lock);
	if ((cfg & BIT(0)) || owners || memchr_inv(words, 0, count * sizeof(*words))) {
		ordering_errors++;
		return -EIO;
	}
	row_writes++;
	return 0;
}

static int rtl9602c_ipmc_quiesce(struct rtl9602c_eth *e) { return 0; }
static int gpon_flow_offload_flush(void *fo)
{
	lockdep_assert_held(&rtl9602c_l34_tc_mutex);
	if ((cfg & BIT(0)) || ep.l34.provisioned || !ep.l34.retiring) {
		ordering_errors++;
		return -EIO;
	}
	deletion_attempts++;
	if (READ_ONCE(fail_delete))
		return -ETIMEDOUT;
	owners = 0;
	return 0;
}

int rtl9602c_l34_wan_release(struct rtl9602c_l34 *l, bool core_empty);
int rtl9602c_l34_quiesce(struct rtl9602c_l34 *l);
#include "production.inc"

static int arm(void)
{
	struct net_device *ppp = dev_get_by_name(&init_net, "pppoe-wan");
	struct net_device_path_stack stack;
	struct gpon_edge edge;
	const char *why;
	int ret, lower_ifindex;

	if (!ppp)
		return -ENODEV;
	mutex_lock(&rtl9602c_l34_tc_mutex);
	if (ep.l34.retiring || ep.l34.engine_on) {
		ret = -EBUSY;
		goto out;
	}
	rcu_read_lock();
	ret = dev_fill_forward_path(ppp, ep.wan_ndev->dev_addr, &stack);
	if (ret || stack.num_paths != 3 || stack.path[0].type != DEV_PATH_PPPOE) {
		rcu_read_unlock();
		ret = -EPROTO;
		goto out;
	}
	ret = gpon_edge_read_via(ep.ndev, ep.wan_ndev, 0xcb007108, ep.wan_ndev,
				 stack.path[0].encap.h_dest, stack.path[0].encap.id,
				 &edge, &why);
	lower_ifindex = stack.path[1].dev->ifindex;
	rcu_read_unlock();
	if (ret || edge.wan_ifindex != ppp->ifindex || edge.wan_vlan != 20 ||
	    edge.wan_lower_ifindex != lower_ifindex) {
		ret = ret ?: -EPROTO;
		goto out;
	}
	ep.l34.edge = edge;
	ep.l34.provisioned = ep.l34.engine_on = true;
	cfg = BIT(0) | BIT(8);
	owners = 1;
	deletion_attempts = row_writes = ordering_errors = 0;
out:
	mutex_unlock(&rtl9602c_l34_tc_mutex);
	dev_put(ppp);
	return ret;
}

static int show(struct seq_file *s, void *unused)
{
	mutex_lock(&rtl9602c_l34_tc_mutex);
	seq_printf(s, "sid=%u engine=%u provisioned=%u retiring=%u owners=%u rows=%u errors=%u attempts=%u\n",
		   ep.l34.edge.wan_pppoe_sid, !!(cfg & BIT(0)), ep.l34.provisioned,
		   ep.l34.retiring, owners, row_writes, ordering_errors, deletion_attempts);
	mutex_unlock(&rtl9602c_l34_tc_mutex);
	return 0;
}
static int open_status(struct inode *ino, struct file *file) { return single_open(file, show, NULL); }
static void stop_watching(void)
{
	if (!watching)
		return;
	unregister_netdevice_notifier(&ep.l34_dev_nb);
	unregister_inetaddr_notifier(&ep.l34_addr_nb);
	cancel_work_sync(&ep.l34_retire_work);
	dev_put(ep.wan_ndev);
	dev_put(ep.ndev);
	watching = false;
}

static ssize_t control(struct file *file, const char __user *buf, size_t len, loff_t *off)
{
	char command[8];
	int ret;

	if (!len || len >= sizeof(command) || copy_from_user(command, buf, len))
		return -EINVAL;
	command[len] = '\0';
	if (!watching)
		return -ENODEV;
	if (sysfs_streq(command, "arm"))
		ret = arm();
	else if (sysfs_streq(command, "retry")) {
		mutex_lock(&rtl9602c_l34_tc_mutex);
		ret = ep.l34.retiring ? rtl9602c_l34_retire_edge(&ep) : 0;
		mutex_unlock(&rtl9602c_l34_tc_mutex);
	} else if (sysfs_streq(command, "stop")) {
		stop_watching();
		ret = 0;
	} else
		return -EINVAL;
	return ret ? ret : len;
}
static const struct proc_ops ops = {
	.proc_open = open_status, .proc_read = seq_read, .proc_write = control,
	.proc_lseek = seq_lseek, .proc_release = single_release,
};

static int __init probe_init(void)
{
	int ret = -ENODEV;

	ep.ndev = dev_get_by_name(&init_net, "eth0");
	ep.wan_ndev = dev_get_by_name(&init_net, "gpon0");
	if (!ep.ndev || !ep.wan_ndev)
		goto put;
	ep.dev = &ep.ndev->dev;
	ep.fo = &ep;
	mutex_init(&ep.l34.lock);
	ep.l34.ready = true;
	ret = rtl9602c_l34_watch_edge(&ep);
	if (ret)
		goto put;
	proc = proc_create("hg1_l34_session", 0600, NULL, &ops);
	if (proc) {
		watching = true;
		return 0;
	}
	ret = -ENOMEM;
	unregister_netdevice_notifier(&ep.l34_dev_nb);
	unregister_inetaddr_notifier(&ep.l34_addr_nb);
	cancel_work_sync(&ep.l34_retire_work);
put:
	if (ep.wan_ndev)
		dev_put(ep.wan_ndev);
	if (ep.ndev)
		dev_put(ep.ndev);
	return ret;
}
static void __exit probe_exit(void)
{
	proc_remove(proc);
	stop_watching();
}
module_init(probe_init);
module_exit(probe_exit);
MODULE_DESCRIPTION("HG1 L34 lifetime test for the Malta control kernel");
MODULE_LICENSE("GPL");
