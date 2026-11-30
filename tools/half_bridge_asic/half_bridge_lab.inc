/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Isolated RTL9602C PPPoE /32 qualification. Included only in the RAM
 * Ethernet diagnostic with its virtual-MAC and VLAN fixture in the DT.
 */
#if IS_ENABLED(CONFIG_MTD_LUNA_NOR_WRITE)
#error This probe needs a read-only NOR kernel
#endif

#include <linux/crc32.h>
#include <linux/of.h>
#include <linux/unaligned.h>

#define HALF_VM_ENABLE		0x20418u /* virtual MAC on copper port 1 */
#define HALF_VM_RX		0x2041cu
#define HALF_VM_TX		0x20420u
#define HALF_VM_DATA_VALID	BIT(8)
#define HALF_ALE_CONTROL	0x28000u
#define HALF_ALE_VALID		BIT(21)
#define HALF_ALE_RESULT		0x28148u
#define HALF_ALE_WORDS		13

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
static const u8 half_other_mac[ETH_ALEN] = { 2, 0x48, 0x47, 1, 0, 9 };
static const char * const half_labels[] = {
	"upload_before", "download_before", "upload", "download",
	"other_owner", "other_session", "upload_retired", "download_retired",
};

struct half_result {
	int wire_len;
	u8 wire[128];
	u32 hsa[HALF_ALE_WORDS];
	u32 before, after;
};

static struct half_result half_results[ARRAY_SIZE(half_labels)];
static DEFINE_MUTEX(half_lab_lock);
static struct l34_flow half_lab_flow;
static struct l34_flow half_lab_neigh;
static bool half_lab_ran;
static int half_lab_setup_status, half_lab_install_status, half_lab_retire_status;

static u16 half_checksum(const u8 *p, size_t len, u32 sum)
{
	while (len >= 2) {
		sum += get_unaligned_be16(p);
		p += 2;
		len -= 2;
	}
	if (len)
		sum += (u16)*p << 8;
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	return (u16)~sum;
}

static size_t half_frame(u8 *frame, unsigned int seq, bool down, bool wrong)
{
	u32 src = down ? HALF_SERVER_IP : HALF_CLIENT_IP;
	u32 dst = down ? HALF_CLIENT_IP : HALF_SERVER_IP;
	unsigned int ipoff = down ? 26 : 18;
	u8 *ip = frame + ipoff;
	u8 *udp = ip + 20;
	u32 pseudo;
	u16 csum;
	const size_t payload_len = 28;
	const size_t udp_len = 8 + payload_len;
	const size_t ip_len = 20 + udp_len;
	const size_t len = ipoff + ip_len;

	ether_addr_copy(frame, down ? half_wan_mac : half_lan_mac);
	ether_addr_copy(frame + ETH_ALEN, down ? half_ac_mac :
			(wrong ? half_other_mac : half_client_mac));
	put_unaligned_be16(ETH_P_8021Q, frame + 12);
	put_unaligned_be16(down ? HALF_WAN_VID : HALF_LAN_VID, frame + 14);
	put_unaligned_be16(down ? ETH_P_PPP_SES : ETH_P_IP, frame + 16);
	if (down) {
		frame[18] = 0x11;
		put_unaligned_be16(HALF_SESSION + wrong, frame + 20);
		put_unaligned_be16(ip_len + 2, frame + 22);
		put_unaligned_be16(0x21, frame + 24);
	}
	ip[0] = 0x45;
	put_unaligned_be16(ip_len, ip + 2);
	put_unaligned_be16(0x4720 + seq, ip + 4);
	put_unaligned_be16(0x4000, ip + 6);
	ip[8] = 64;
	ip[9] = IPPROTO_UDP;
	put_unaligned_be32(src, ip + 12);
	put_unaligned_be32(dst, ip + 16);
	put_unaligned_be16(half_checksum(ip, 20, 0), ip + 10);
	put_unaligned_be16(down ? HALF_SERVER_PORT : HALF_CLIENT_PORT, udp);
	put_unaligned_be16(down ? HALF_CLIENT_PORT : HALF_SERVER_PORT, udp + 2);
	put_unaligned_be16(udp_len, udp + 4);
	memset(udp + 8, 0x30 + seq, payload_len);
	pseudo = (src >> 16) + (src & 0xffff) + (dst >> 16) + (dst & 0xffff);
	pseudo += IPPROTO_UDP + udp_len;
	csum = half_checksum(udp, udp_len, pseudo);
	put_unaligned_be16(csum ? csum : 0xffff, udp + 6);
	put_unaligned_le32(crc32_le(~0U, frame, len) ^ ~0U, frame + len);
	return len + 4;
}

/*
 * The direct L34 lookup is independent of the virtual Ethernet clock.
 * It starts after MAC parsing and ingress ACLs.
 */
#define HALF_L34_TEST_ACTIVE BIT(1)
#define HALF_L34_TEST_BUSY BIT(0)
struct half_l34_result {
	int status;
	u32 control;
	u32 output[L34_HSA_WORDS];
};

static struct half_l34_result half_l34_results[ARRAY_SIZE(half_labels)];

static void half_direct_lookup(struct rtl9602c_l34 *l, unsigned int seq, bool down, bool wrong)
{
	struct half_l34_result *s = &half_l34_results[seq];
	u32 hsb[L34_HSB_WORDS] = {};
	u32 hsa_saved[L34_HSA_WORDS], hsb_saved[L34_HSB_WORDS];
	const u32 sentinel = 0xa55ac33c;
	u32 saved, ctrl;
	unsigned int i, j;
	bool changed = false;

	saved = l34_rd(l, L34_HSBA_CTRL);
	s->status = -EBUSY;
	if (saved & (HALF_L34_TEST_BUSY | HALF_L34_TEST_ACTIVE))
		return;
	for (i = 0; i < L34_HSB_WORDS; i++)
		hsb_saved[i] = l34_rd(l, L34_HSB_DESC0 + i * 4);
	for (i = 0; i < L34_HSA_WORDS; i++)
		hsa_saved[i] = l34_rd(l, L34_HSA_DESC0 + i * 4);
	ctrl = saved & ~GENMASK(4, 0);
	l34_wr(l, L34_HSBA_CTRL, ctrl);

	l34_mac48_set(hsb, 0, down ? half_wan_mac : half_lan_mac);
	l34_field_set(hsb, 48, 16, down ? HALF_SERVER_PORT : HALF_CLIENT_PORT);
	l34_field_set(hsb, 64, 32, down ? HALF_SERVER_IP : HALF_CLIENT_IP);
	l34_field_set(hsb, 96, 32, down ? HALF_CLIENT_IP : HALF_SERVER_IP);
	l34_field_set(hsb, 224, 16, down ? HALF_SESSION + wrong : 0);
	l34_field_set(hsb, 240, 16, down ? HALF_CLIENT_PORT : HALF_SERVER_PORT);
	l34_field_set(hsb, 256, 14, down ? 86 : 78);
	l34_field_set(hsb, 270, 12, down ? HALF_WAN_VID : HALF_LAN_VID);
	l34_field_set(hsb, 282, 5, HALF_COPPER);
	l34_field_set(hsb, 287, 1, 1); /* C-tag parsed */
	l34_field_set(hsb, 288, 8, IPPROTO_UDP);
	l34_field_set(hsb, 296, 3, 6); /* UDP */
	l34_field_set(hsb, 299, 2, wrong && !down ? 1 : 2); /* TTL state */
	l34_field_set(hsb, 302, 1, down);
	l34_field_set(hsb, 306, 2, 3); /* L3 and L4 checks passed */
	l34_field_set(hsb, 311, 1, down);
	l34_field_set(hsb, 427, 1, 1); /* matched a routing MAC */

	s->status = -EIO;
	/* The IP word is entirely defined. Leave reserved output bits alone. */
	l34_wr(l, L34_HSA_DESC0, sentinel);
	if (l34_rd(l, L34_HSA_DESC0) != sentinel)
		goto restore_lookup;
	for (i = 0; i < L34_HSB_WORDS; i++) {
		l34_wr(l, L34_HSB_DESC0 + i * 4, hsb[i]);
		if (l34_rd(l, L34_HSB_DESC0 + i * 4) != hsb[i])
			goto restore_lookup;
	}
	l34_wr(l, L34_HSBA_CTRL, ctrl | HALF_L34_TEST_ACTIVE);
	for (i = 0; i < 200; i++) {
		s->control = l34_rd(l, L34_HSBA_CTRL);
		if (!(s->control & HALF_L34_TEST_BUSY)) {
			for (j = 0; j < L34_HSA_WORDS; j++)
				s->output[j] = l34_rd(l, L34_HSA_DESC0 + j * 4);
			changed = s->output[0] != sentinel;
			for (j = 1; j < L34_HSA_WORDS; j++)
				changed |= s->output[j] != hsa_saved[j];
			if (changed)
				break;
		}
		udelay(2);
	}
	s->status = s->control & HALF_L34_TEST_BUSY ? -ETIMEDOUT :
		(changed ? 0 : -ENODATA);
restore_lookup:
	l34_wr(l, L34_HSBA_CTRL, ctrl);
	for (i = 0; i < L34_HSB_WORDS; i++)
		l34_wr(l, L34_HSB_DESC0 + i * 4, hsb_saved[i]);
	for (i = 0; i < L34_HSA_WORDS; i++)
		l34_wr(l, L34_HSA_DESC0 + i * 4, hsa_saved[i]);
	l34_wr(l, L34_HSBA_CTRL, saved);
}

static void half_vm_write(struct rtl9602c_l34 *l, u32 value)
{
	l34_wr(l, HALF_VM_RX, value);
	udelay(2);
}

static int half_vm_read(struct rtl9602c_l34 *l, u8 *buf, size_t size)
{
	unsigned int i;
	u32 value;

	for (i = 0; i < 4096; i++) {
		value = l34_rd(l, HALF_VM_TX);
		if ((value & 0x1ff) == (HALF_VM_DATA_VALID | 0xd5))
			break;
		udelay(2);
	}
	if (i == 4096)
		return -ENOMSG;
	for (i = 0; i < size; i++) {
		udelay(2);
		value = l34_rd(l, HALF_VM_TX);
		if (!(value & HALF_VM_DATA_VALID))
			return i;
		buf[i] = value & 0xff;
	}
	return -EMSGSIZE;
}

static void half_inject(struct rtl9602c_l34 *l, unsigned int seq, bool down, bool wrong)
{
	struct half_result *r = &half_results[seq];
	u8 frame[100] = {};
	size_t len = half_frame(frame, seq, down, wrong);
	unsigned int i;

	r->before = l34_rd(l, HALF_ALE_CONTROL);
	for (i = 0; i < 12; i++)
		half_vm_write(l, 0);
	for (i = 0; i < 8; i++)
		half_vm_write(l, HALF_VM_DATA_VALID | (i == 7 ? 0xd5 : 0x55));
	for (i = 0; i < len; i++)
		half_vm_write(l, HALF_VM_DATA_VALID | frame[i]);
	for (i = 0; i < 12; i++)
		half_vm_write(l, 0);
	r->wire_len = half_vm_read(l, r->wire, sizeof(r->wire));
	r->after = l34_rd(l, HALF_ALE_CONTROL);
	if (r->after & HALF_ALE_VALID)
		for (i = 0; i < HALF_ALE_WORDS; i++)
			r->hsa[i] = l34_rd(l, HALF_ALE_RESULT + 4 * i);
	half_direct_lookup(l, seq, down, wrong);
}

static int half_configure(struct rtl9602c_l34 *l)
{
	int ret;

	rtl9602c_l34_allow(l);
	ret = rtl9602c_l34_wan_setup(l, L34_NETIF_WAN, HALF_CLIENT_IP,
				     half_wan_mac, HALF_AC_IP, half_ac_mac,
				     HALF_COPPER, HALF_WAN_VID, HALF_SESSION, 1492);
	if (ret)
		return ret;
	ret = rtl9602c_l34_lan_setup(l, L34_NETIF_LAN, HALF_LAN_IP,
				     half_lan_mac, HALF_CLIENT_IP, 32, HALF_LAN_VID);
	if (ret)
		return ret;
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
		return ret;
	return l34_neigh_add(l, &half_lab_neigh, HALF_CLIENT_IP, half_client_mac, NULL);
}

static int half_lab_test(struct rtl9602c_l34 *l, const char *command)
{
	u32 virtual_mac, ale_control;
	int ret;

	if (!of_property_read_bool(of_root, "openwrt,hg1-half-asic-test") ||
	    !sysfs_streq(command, "z half"))
		return -EOPNOTSUPP;

	mutex_lock(&half_lab_lock);
	if (half_lab_ran || l->provisioned || l34_has_owners(l)) {
		ret = -EBUSY;
		goto unlock;
	}
	virtual_mac = l34_rd(l, HALF_VM_ENABLE);
	ale_control = l34_rd(l, HALF_ALE_CONTROL);
	if ((virtual_mac & BIT(0)) || (ale_control & 3)) {
		ret = -EBUSY;
		goto unlock;
	}
	half_lab_ran = true;
	l34_wr(l, HALF_VM_ENABLE, virtual_mac | BIT(0));
	if (!(l34_rd(l, HALF_VM_ENABLE) & BIT(0))) {
		ret = -EIO;
		goto restore;
	}
	/* Capture real parser input. The virtual MAC consumes port 1 output. */
	l34_wr(l, HALF_ALE_CONTROL, ale_control & ~0x1fu);
	half_lab_setup_status = ret = half_configure(l);
	if (ret)
		goto restore;
	half_inject(l, 0, false, false);
	half_inject(l, 1, true, false);

	half_lab_flow = (struct l34_flow) {
		.l4proto = IPPROTO_UDP,
		.orig_sip = HALF_CLIENT_IP, .nat_sip = HALF_CLIENT_IP,
		.orig_sport = HALF_CLIENT_PORT, .nat_sport = HALF_CLIENT_PORT,
		.orig_dip = HALF_SERVER_IP, .orig_dport = HALF_SERVER_PORT,
		.egress_netif = L34_NETIF_WAN, .nexthop = L34_NETIF_WAN,
	};
	half_lab_install_status = ret = rtl9602c_l34_flow_add(l, &half_lab_flow);
	if (ret)
		goto restore;
	half_inject(l, 2, false, false);
	half_inject(l, 3, true, false);
	half_inject(l, 4, false, true);
	half_inject(l, 5, true, true);
	ret = rtl9602c_l34_flow_del(l, &half_lab_flow);
	if (!ret) {
		half_inject(l, 6, false, false);
		half_inject(l, 7, true, false);
	}
restore:
	half_lab_retire_status = rtl9602c_l34_inhibit(l);
	if (!half_lab_retire_status)
		half_lab_retire_status = rtl9602c_l34_flow_del(l, &half_lab_flow);
	if (!half_lab_retire_status && half_lab_neigh.neigh_owned)
		half_lab_retire_status = l34_neigh_del(l, &half_lab_neigh);
	l34_wr(l, HALF_ALE_CONTROL, ale_control & ~BIT(0));
	l34_wr(l, HALF_VM_ENABLE, virtual_mac);
	if (!ret)
		ret = half_lab_retire_status;
unlock:
	mutex_unlock(&half_lab_lock);
	return ret;
}

static void half_lab_show(struct seq_file *sf)
{
	unsigned int i, j;

	mutex_lock(&half_lab_lock);
	if (!half_lab_ran)
		goto unlock;
	seq_printf(sf, "half_asic setup %d install %d retired %d\n",
		   half_lab_setup_status, half_lab_install_status, half_lab_retire_status);
	for (i = 0; i < ARRAY_SIZE(half_results); i++) {
		const struct half_result *r = &half_results[i];

		seq_printf(sf, "half_asic %s length %d control %08x %08x hsa",
			   half_labels[i], r->wire_len, r->before, r->after);
		for (j = 0; j < HALF_ALE_WORDS; j++)
			seq_printf(sf, " %08x", r->hsa[j]);
		seq_puts(sf, " wire ");
		for (j = 0; r->wire_len > 0 && j < r->wire_len; j++)
			seq_printf(sf, "%02x", r->wire[j]);
		seq_putc(sf, '\n');
	}
	for (i = 0; i < ARRAY_SIZE(half_labels); i++) {
		const struct half_l34_result *s = &half_l34_results[i];

		seq_printf(sf, "half_l34 %s status %d control %08x", half_labels[i],
			   s->status, s->control);
		for (j = 0; j < L34_HSA_WORDS; j++)
			seq_printf(sf, " %08x", s->output[j]);
		seq_putc(sf, '\n');
	}
unlock:
	mutex_unlock(&half_lab_lock);
}
