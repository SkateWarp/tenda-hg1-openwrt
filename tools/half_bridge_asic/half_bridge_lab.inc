/* SPDX-License-Identifier: GPL-2.0-only */
/* Lab-only PPPoE /32 test. All traffic is confined to two copper VLANs. */
#if IS_ENABLED(CONFIG_MTD_LUNA_NOR_WRITE)
#error This probe needs a read-only NOR kernel
#endif

#include <linux/of.h>
#include <linux/workqueue.h>

#define HALF_LAN_VID	3901
#define HALF_WAN_VID	3902
#define HALF_COPPER	1
#define HALF_SESSION	0x2345
#define HALF_CLIENT_IP	0xc6336402u /* 198.51.100.2 */
#define HALF_AC_IP	0xc6336401u
#define HALF_SERVER_IP	0xcb007107u
#define HALF_LAN_IP	0xc0000201u
#define HALF_CLIENT_PORT 42000u
#define HALF_SERVER_PORT 29100u

static const u8 half_lan_mac[ETH_ALEN] = { 2, 0x48, 0x47, 1, 0, 1 };
static const u8 half_client_mac[ETH_ALEN] = { 2, 0x48, 0x47, 1, 0, 2 };
static const u8 half_wan_mac[ETH_ALEN] = { 2, 0x48, 0x47, 2, 0, 2 };
static const u8 half_ac_mac[ETH_ALEN] = { 2, 0x48, 0x47, 2, 0, 1 };

static DEFINE_MUTEX(half_wire_lock);
static struct rtl9602c_l34 *half_wire_owner;
static struct l34_flow half_wire_flow;
static struct l34_flow half_wire_neigh;

static int half_wire_stop(struct rtl9602c_l34 *l)
{
	int ret = rtl9602c_l34_inhibit(l);

	if (ret)
		return ret;
	ret = rtl9602c_l34_flow_del(l, &half_wire_flow);
	if (ret)
		return ret;
	if (half_wire_neigh.neigh_owned)
		ret = l34_neigh_del(l, &half_wire_neigh);
	if (!ret)
		half_wire_owner = NULL;
	return ret;
}

static void half_wire_expire(struct work_struct *work)
{
	mutex_lock(&half_wire_lock);
	if (half_wire_owner && half_wire_stop(half_wire_owner))
		pr_warn("hg1-half-wire: timeout cleanup reported an error\n");
	mutex_unlock(&half_wire_lock);
}
static DECLARE_DELAYED_WORK(half_wire_timeout, half_wire_expire);

static int half_wire_prepare(struct rtl9602c_l34 *l)
{
	int ret;

	if (half_wire_owner || l->provisioned || l34_has_owners(l))
		return -EBUSY;
	half_wire_owner = l;

	rtl9602c_l34_allow(l);
	ret = rtl9602c_l34_wan_setup(l, L34_NETIF_WAN, HALF_CLIENT_IP,
				     half_wan_mac, HALF_AC_IP, half_ac_mac,
				     HALF_COPPER, HALF_WAN_VID, HALF_SESSION, 1492);
	if (ret)
		goto rollback;
	ret = rtl9602c_l34_lan_setup(l, L34_NETIF_LAN, HALF_LAN_IP,
				     half_lan_mac, HALF_CLIENT_IP, 32, HALF_LAN_VID);
	if (ret)
		goto rollback;
	l->edge.wan_ip = HALF_CLIENT_IP;
	l->edge.gw_ip = HALF_AC_IP;
	l->edge.lan_net = HALF_CLIENT_IP;
	l->edge.lan_prefix = 32;
	l->edge.wan_vlan = HALF_WAN_VID;
	l->edge.lan_vlan = HALF_LAN_VID;
	l->edge.wan_pppoe_sid = HALF_SESSION;
	ether_addr_copy(l->edge.gw_mac, half_ac_mac);
	ether_addr_copy(l->edge.lan_mac, half_lan_mac);
	l->provisioned = true;
	ret = l2uc_add_static(l, half_client_mac, HALF_COPPER);
	if (ret < 0)
		goto rollback;
	ret = l34_neigh_add(l, &half_wire_neigh, HALF_CLIENT_IP, half_client_mac, NULL);
	if (ret)
		goto rollback;
	schedule_delayed_work(&half_wire_timeout, msecs_to_jiffies(150000));
	return 0;
rollback:
	if (half_wire_stop(l))
		pr_warn("hg1-half-wire: setup cleanup reported an error\n");
	return ret;
}

static int half_wire_install(struct rtl9602c_l34 *l)
{
	int ret;

	if (half_wire_flow.out_owned || half_wire_flow.in_owned)
		return -EBUSY;
	half_wire_flow = (struct l34_flow) {
		.l4proto = IPPROTO_UDP,
		.orig_sip = HALF_CLIENT_IP, .nat_sip = HALF_CLIENT_IP,
		.orig_sport = HALF_CLIENT_PORT, .nat_sport = HALF_CLIENT_PORT,
		.orig_dip = HALF_SERVER_IP, .orig_dport = HALF_SERVER_PORT,
		.egress_netif = L34_NETIF_WAN, .nexthop = L34_NETIF_WAN,
	};
	ret = rtl9602c_l34_flow_add(l, &half_wire_flow);
	if (ret && half_wire_stop(l))
		pr_warn("hg1-half-wire: install cleanup reported an error\n");
	return ret;
}

static int half_lab_test(struct rtl9602c_l34 *l, const char *command)
{
	int ret = -EINVAL;

	if (!of_property_read_bool(of_root, "openwrt,hg1-half-asic-test"))
		return -EOPNOTSUPP;
	mutex_lock(&half_wire_lock);
	if (sysfs_streq(command, "z wire prepare")) {
		ret = half_wire_prepare(l);
	} else if (half_wire_owner != l) {
		ret = sysfs_streq(command, "z wire stop") ? 0 : -ENXIO;
	} else if (sysfs_streq(command, "z wire install")) {
		ret = half_wire_install(l);
	} else if (sysfs_streq(command, "z wire clear")) {
		ret = rtl9602c_l34_flow_del(l, &half_wire_flow);
		if (ret && half_wire_stop(l))
			pr_warn("hg1-half-wire: table cleanup reported an error\n");
	} else if (sysfs_streq(command, "z wire stop")) {
		cancel_delayed_work(&half_wire_timeout);
		ret = half_wire_stop(l);
	}
	mutex_unlock(&half_wire_lock);
	return ret;
}

static void half_lab_show(struct seq_file *sf)
{
	mutex_lock(&half_wire_lock);
	seq_printf(sf, "half_asic setup=%u installed=%u out=%u in=%u udp=%u\n",
		   !!half_wire_owner, half_wire_flow.installed,
		   half_wire_flow.hw_index, half_wire_flow.naptr_index, HALF_CLIENT_PORT);
	mutex_unlock(&half_wire_lock);
}
