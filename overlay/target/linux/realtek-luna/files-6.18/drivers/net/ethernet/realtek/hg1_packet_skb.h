/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HG1_PACKET_SKB_H
#define HG1_PACKET_SKB_H

#include <gpon_omci_packet.h>

/* The NIC owns a linear Ethernet frame, without FCS or an out-of-band tag.
 * Keep shared packet bytes private and reserve the entire possible expansion
 * before the common writer commits anything. TX completes partial checksums
 * before this call; RX establishes its protocol/header offsets afterwards. */
static bool hg1_packet_apply(struct sk_buff *skb, const struct gpon_vlan_packet *packet,
			     typeof(&gpon_packet_write) write_frame)
{
	unsigned int length = skb->len, before = length;
	int extra;

	if (packet->tags > GPON_PACKET_TAGS || packet->ether_offset > length ||
	    packet->ether_offset < 12)
		return false;
	extra = 12 + 4 * packet->tags - (int)packet->ether_offset;
	/* Insertion moves the payload as well as the header. Header-only write
	 * ownership is insufficient when another skb still shares that payload. */
	if (skb_cow(skb, 0))
		return false;
	if (extra > skb_tailroom(skb) &&
	    pskb_expand_head(skb, 0, extra - skb_tailroom(skb), GFP_ATOMIC))
		return false;
	if (!write_frame(skb->data, &length, before + skb_tailroom(skb), packet))
		return false;
	if (length > before)
		skb_put(skb, length - before);
	else if (length < before)
		skb_trim(skb, length);
	skb_reset_mac_header(skb);
	return true;
}

#endif
