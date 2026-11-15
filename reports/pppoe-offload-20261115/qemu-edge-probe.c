// SPDX-License-Identifier: GPL-2.0-only
#include <linux/etherdevice.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <net/net_namespace.h>
#include "gpon_edge.h"

static struct proc_dir_entry *entry;

static int show_edge(struct seq_file *m, void *unused)
{
	struct net_device *wan = dev_get_by_name(&init_net, "gpon0");
	struct net_device *ppp = dev_get_by_name(&init_net, "pppoe-wan");
	struct net_device *lan = dev_get_by_name(&init_net, "eth0");
	struct net_device_path_stack stack;
	struct gpon_edge first, second;
	u8 ac[ETH_ALEN], bad_ac[ETH_ALEN];
	const char *why;
	int ret = -ENODEV;
	u16 sid;

	if (!wan || !ppp || !lan)
		goto out;
	rcu_read_lock();
	ret = dev_fill_forward_path(ppp, wan->dev_addr, &stack);
	if (!ret && stack.num_paths == 3 && stack.path[0].type == DEV_PATH_PPPOE &&
	    stack.path[1].type == DEV_PATH_VLAN && stack.path[2].dev == wan) {
		sid = stack.path[0].encap.id;
		ether_addr_copy(ac, stack.path[0].encap.h_dest);
	} else {
		ret = -EPROTO;
	}
	rcu_read_unlock();
	if (ret)
		goto out;
	if (!sid || !is_valid_ether_addr(ac)) {
		ret = -EINVAL;
		goto out;
	}
	ret = gpon_edge_read_via(lan, wan, 0xcb007108, wan, ac, sid, &first, &why);
	if (ret) {
		pr_err("hg1_pppoe_probe: initial route: %s (%d)\n", why, ret);
		goto out;
	}
	ret = gpon_edge_read_via(lan, wan, 0xcb007109, wan, ac, sid, &second, &why);
	if (ret || !gpon_edge_same(&first, &second) || first.wan_vlan != 20 ||
	    first.wan_pppoe_sid != sid || first.wan_mtu != 1492 ||
	    first.gw_ip != 0xc6336401u ||
	    first.lan_ip != 0xc0000201u || !ether_addr_equal(first.gw_mac, ac)) {
		pr_err("hg1_pppoe_probe: inconsistent edge: ret=%d same=%d vlan=%u sid=%u mtu=%u wan=%08x peer=%08x lan=%08x\n",
		       ret, !ret && gpon_edge_same(&first, &second), first.wan_vlan,
		       first.wan_pppoe_sid, first.wan_mtu, first.wan_ip, first.gw_ip, first.lan_ip);
		ret = -EREMOTE;
		goto out;
	}
	ether_addr_copy(bad_ac, ac);
	bad_ac[ETH_ALEN - 1] ^= 1;
	if (gpon_edge_read_via(lan, wan, 0xcb007108, wan, bad_ac, sid, &second, &why) != -EOPNOTSUPP ||
	    gpon_edge_read_via(lan, wan, 0xcb007108, wan, ac, sid == 65 ? 33 : sid - 1, &second, &why) != -EOPNOTSUPP) {
		ret = -EIO;
		goto out;
	}
	seq_printf(m, "hg1_pppoe_probe: PASS sid=%u vid=%u peer=%08x wan=%08x two_destinations=1 stale_actions_rejected=1\n",
		sid, first.wan_vlan, first.gw_ip, first.wan_ip);
	ret = 0;
out:
	if (ret)
		pr_err("hg1_pppoe_probe: failed (%d)\n", ret);
	if (lan)
		dev_put(lan);
	if (ppp)
		dev_put(ppp);
	if (wan)
		dev_put(wan);
	return ret;
}

static int __init hg1_pppoe_probe_init(void)
{
	entry = proc_create_single("hg1_pppoe_probe", 0400, NULL, show_edge);
	return entry ? 0 : -ENOMEM;
}

static void __exit hg1_pppoe_probe_exit(void)
{
	proc_remove(entry);
}
module_init(hg1_pppoe_probe_init);
module_exit(hg1_pppoe_probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("HG1 PPPoE route regression probe for the Malta lab");
