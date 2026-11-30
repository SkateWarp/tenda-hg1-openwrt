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

/*
 * Each MAC rule traps one differing source bit. The IPv4 rule traps
 * a miss from an exact source range. Destination MAC, ingress port
 * and EtherType scope both guards to the test LAN.
 */
#include "luna_l2_access.h"

#define HALF_GUARD_MAC_TEMPLATE	1
#define HALF_GUARD_IPV4_TEMPLATE	2
#define HALF_GUARD_TEMPLATE_REG	0x15010u
#define HALF_GUARD_ACTION_REG	0x15048u
#define HALF_GUARD_ACTION		BIT(4)
#define HALF_GUARD_RULE		2
#define HALF_GUARD_MAC_RULES	48
#define HALF_GUARD_IP_RULES	1
#define HALF_GUARD_RULES		(HALF_GUARD_MAC_RULES + HALF_GUARD_IP_RULES + 1)
#define HALF_GUARD_RULE_TABLE	2
#define HALF_GUARD_ACT_TABLE	3
#define HALF_GUARD_DATA_BASE	128
#define HALF_GUARD_ADDR_SHIFT	9
#define HALF_GUARD_RULE_WORDS	5
#define HALF_GUARD_ACT_WORDS	3
#define HALF_GUARD_PORTS		GENMASK(15, 10)
#define HALF_IP_RANGE		0x151ecu
#define HALF_IP_RANGE_TYPE	GENMASK(2, 0)
#define HALF_IP_RANGE_SIP	1
#define HALF_IP_RANGE_FIELD	0x36

static bool half_guard_claimed;
static unsigned int half_guard_written;
static u32 half_guard_template[4];
static u32 half_guard_range[5];

static int half_guard_set_range(struct rtl9602c_l34 *l)
{
	/* The register block is ordered from the type to the low bounds. */
	u32 words[] = {
		(half_guard_range[0] & ~HALF_IP_RANGE_TYPE) | HALF_IP_RANGE_SIP,
		0, HALF_CLIENT_IP, 0, HALF_CLIENT_IP,
	};
	unsigned int i;

	for (i = 1; i < ARRAY_SIZE(words); i++) {
		l34_wr(l, HALF_IP_RANGE + i * 4, words[i]);
		if (l34_rd(l, HALF_IP_RANGE + i * 4) != words[i])
			return -EIO;
	}
	l34_wr(l, HALF_IP_RANGE, words[0]);
	return l34_rd(l, HALF_IP_RANGE) == words[0] ? 0 : -EIO;
}

static int half_guard_remove(struct rtl9602c_l34 *l)
{
	const u32 zero[HALF_GUARD_RULE_WORDS] = {};
	unsigned int i;
	int ret;

	if (!half_guard_claimed)
		return 0;
	if (READ_ONCE(l->engine_on))
		return -EBUSY;
	for (i = 0; i < half_guard_written; i++) {
		u16 row = HALF_GUARD_RULE + i;

		l34_wr(l, HALF_GUARD_ACTION_REG + row * 4, 0);
		ret = luna_tbl_write(l->sw, HALF_GUARD_ADDR_SHIFT, HALF_GUARD_RULE_TABLE,
				     HALF_GUARD_DATA_BASE + row, zero, HALF_GUARD_RULE_WORDS);
		if (ret)
			return ret;
		ret = luna_tbl_write(l->sw, HALF_GUARD_ADDR_SHIFT, HALF_GUARD_RULE_TABLE,
				     row, zero, HALF_GUARD_RULE_WORDS);
		if (ret)
			return ret;
		ret = luna_tbl_write(l->sw, HALF_GUARD_ADDR_SHIFT, HALF_GUARD_ACT_TABLE,
				     row, zero, HALF_GUARD_ACT_WORDS);
		if (ret)
			return ret;
	}
	for (i = 0; i < ARRAY_SIZE(half_guard_template); i++)
		l34_wr(l, HALF_GUARD_TEMPLATE_REG + i * 4, half_guard_template[i]);
	l34_wr(l, HALF_IP_RANGE, half_guard_range[0]);
	for (i = 1; i < ARRAY_SIZE(half_guard_range); i++)
		l34_wr(l, HALF_IP_RANGE + i * 4, half_guard_range[i]);
	half_guard_claimed = false;
	half_guard_written = 0;
	return 0;
}

static void half_guard_rule(unsigned int different,
			    u32 data[HALF_GUARD_RULE_WORDS],
			    u32 mask[HALF_GUARD_RULE_WORDS])
{
	u32 value[HALF_GUARD_RULE_WORDS] = {};
	u32 care[HALF_GUARD_RULE_WORDS] = {};
	unsigned int chunk;
	bool ip = different >= HALF_GUARD_MAC_RULES;
	unsigned int dmac_start = ip ? 32 : 64;
	unsigned int ethertype = ip ? 80 : 112;

	value[0] = (ip ? HALF_GUARD_IPV4_TEMPLATE : HALF_GUARD_MAC_TEMPLATE) |
		   (BIT(HALF_COPPER) << 10);
	care[0] = 7 | HALF_GUARD_PORTS;
	if (ip) {
		/* The first field contains range-hit bits 0 through 15. */
		l34_field_set(care, 16, 1, 1);
	} else {
		unsigned int byte = ETH_ALEN - 1 - different / 8;

		l34_field_set(care, 16 + different, 1, 1);
		l34_field_set(value, 16 + different, 1,
			      !(half_client_mac[byte] & BIT(different % 8)));
	}
	for (chunk = 0; chunk < 3; chunk++) {
		unsigned int byte = 4 - 2 * chunk;
		u16 address = (half_lan_mac[byte] << 8) | half_lan_mac[byte + 1];

		l34_field_set(care, dmac_start + 16 * chunk, 16, 0xffff);
		l34_field_set(value, dmac_start + 16 * chunk, 16, address);
	}
	l34_field_set(care, ethertype, 16, 0xffff);
	l34_field_set(value, ethertype, 16, ETH_P_IP);
	for (chunk = 0; chunk < HALF_GUARD_RULE_WORDS; chunk++) {
		data[chunk] = care[chunk] & value[chunk];
		mask[chunk] = care[chunk] & ~value[chunk];
	}
	data[4] |= BIT(16);
}

static int half_guard_install(struct rtl9602c_l34 *l)
{
	static const u32 selectors[] = {
		4 | (5 << 7) | (6 << 14) | (1 << 21),
		2 | (3 << 7) | (7 << 14),
		HALF_IP_RANGE_FIELD | (1 << 7) | (2 << 14) | (3 << 21),
		7,
	};
	u32 data[HALF_GUARD_RULE_WORDS], mask[HALF_GUARD_RULE_WORDS];
	u32 action[HALF_GUARD_ACT_WORDS] = {};
	unsigned int i;
	int ret;

	if (half_guard_claimed || READ_ONCE(l->engine_on))
		return -EBUSY;
	for (i = 0; i < HALF_GUARD_RULES; i++)
		if (l34_rd(l, HALF_GUARD_ACTION_REG + 4 * (HALF_GUARD_RULE + i)))
			return -EBUSY;
	for (i = 0; i < ARRAY_SIZE(half_guard_range); i++)
		half_guard_range[i] = l34_rd(l, HALF_IP_RANGE + i * 4);
	if (half_guard_range[0] & HALF_IP_RANGE_TYPE)
		return -EBUSY;
	for (i = 0; i < ARRAY_SIZE(selectors); i++)
		half_guard_template[i] = l34_rd(l, HALF_GUARD_TEMPLATE_REG + i * 4);
	half_guard_claimed = true;
	ret = half_guard_set_range(l);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(selectors); i++) {
		l34_wr(l, HALF_GUARD_TEMPLATE_REG + i * 4, selectors[i]);
		if (l34_rd(l, HALF_GUARD_TEMPLATE_REG + i * 4) != selectors[i])
			return -EIO;
	}
	l34_field_set(action, 41, 2, 3); /* Ingress forwarding trap */
	for (i = 0; i < HALF_GUARD_RULES; i++) {
		u16 row = HALF_GUARD_RULE + i;

		/* Bookend the MAC rows with the same range-miss rule. */
		if (!i || i == HALF_GUARD_RULES - 1)
			half_guard_rule(HALF_GUARD_MAC_RULES, data, mask);
		else
			half_guard_rule(i - 1, data, mask);
		half_guard_written = i + 1;
		ret = luna_tbl_write(l->sw, HALF_GUARD_ADDR_SHIFT, HALF_GUARD_ACT_TABLE,
				     row, action, HALF_GUARD_ACT_WORDS);
		if (ret)
			return ret;
		ret = luna_tbl_write(l->sw, HALF_GUARD_ADDR_SHIFT, HALF_GUARD_RULE_TABLE,
				     row, mask, HALF_GUARD_RULE_WORDS);
		if (ret)
			return ret;
		ret = luna_tbl_write(l->sw, HALF_GUARD_ADDR_SHIFT, HALF_GUARD_RULE_TABLE,
				     HALF_GUARD_DATA_BASE + row, data, HALF_GUARD_RULE_WORDS);
		if (ret)
			return ret;
		l34_wr(l, HALF_GUARD_ACTION_REG + row * 4, HALF_GUARD_ACTION);
		if (l34_rd(l, HALF_GUARD_ACTION_REG + row * 4) != HALF_GUARD_ACTION)
			return -EIO;
	}
	return 0;
}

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
		ret = half_guard_remove(l);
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
	ret = half_guard_install(l);
	if (ret)
		goto rollback;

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
	seq_printf(sf, "half_asic setup=%u installed=%u out=%u in=%u udp=%u guards=%u\n",
		   !!half_wire_owner, half_wire_flow.installed,
		   half_wire_flow.hw_index, half_wire_flow.naptr_index, HALF_CLIENT_PORT, half_guard_written);
	mutex_unlock(&half_wire_lock);
}
