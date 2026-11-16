/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Packet semantics of G.988 9.3.10-9.3.13 (2022, Amd.2 2025).
 * No kernel objects, allocation or device access. The caller owns admission,
 * immutable policy publication and the eventual Ethernet-buffer mutation. */
#include <linux/string.h>
#include "gpon_omci_packet.h"

static u16 packet_u16(const u8 *p)
{
	return (u16)p[0] << 8 | p[1];
}

static bool packet_tpid(u16 type, const u16 *special, unsigned int count)
{
	unsigned int i;

	if (type == 0x8100 || type == 0x88a8)
		return true;
	for (i = 0; i < count; i++)
		if (special[i] >= 0x0600 && special[i] == type)
			return true;
	return false;
}

/* Classify only complete IP/UDP headers within the IP/PPPoE declared length.
 * Noninitial fragments do not have UDP ports. An IPv6 chain is bounded to
 * eight extension headers; unknown/deeper chains do not match DHCP rules. */
static void packet_protocols(struct gpon_vlan_packet *p, const u8 *b, unsigned int n)
{
	unsigned int hlen, end, off, ext, udp_len;
	u16 type = p->ethertype, src, dst;
	u8 next;
	bool fragmented = false;

	if (type == 0x8864) {
		unsigned int plen;

		if (n < 8 || b[0] != 0x11 || b[1])
			return;
		plen = packet_u16(b + 4);
		if (plen < 2 || plen > n - 6)
			return;
		type = packet_u16(b + 6);
		type = type == 0x0021 ? 0x0800 : type == 0x0057 ? 0x86dd : 0;
		b += 8;
		n = plen - 2;
	}
	if (type == 0x0800) {
		if (n < 20 || b[0] >> 4 != 4)
			return;
		hlen = (b[0] & 15) * 4;
		end = packet_u16(b + 2);
		if (hlen < 20 || hlen > n || end < hlen || end > n)
			return;
		p->protocols |= GPON_PACKET_IP;
		p->dscp = b[1] >> 2;
		if (b[9] != 17 || (packet_u16(b + 6) & 0x1fff))
			return;
		fragmented = !!(b[6] & 0x20);
		off = hlen;
	} else if (type == 0x86dd) {
		if (n < 40 || b[0] >> 4 != 6)
			return;
		end = 40 + packet_u16(b + 4);
		if (end > n)
			return;
		p->protocols |= GPON_PACKET_IP;
		p->dscp = ((b[0] & 15) << 2) | (b[1] >> 6);
		next = b[6];
		off = 40;
		for (ext = 0; next != 17 && ext < 8; ext++) {
			if (off > end || end - off < 8)
				return;
			if (next == 44) {
				if (packet_u16(b + off + 2) & 0xfff8)
					return;
				fragmented = !!(b[off + 3] & 1);
				hlen = 8;
			} else if (next == 0 || next == 43 || next == 60) {
				hlen = (b[off + 1] + 1u) * 8;
			} else if (next == 51) {
				hlen = (b[off + 1] + 2u) * 4;
			} else {
				return;
			}
			if (hlen > end - off)
				return;
			next = b[off];
			off += hlen;
		}
		if (next != 17)
			return;
	} else {
		return;
	}
	if (off > end || end - off < 8)
		return;
	udp_len = packet_u16(b + off + 4);
	if (udp_len < 8 || (!fragmented && udp_len > end - off))
		return;
	src = packet_u16(b + off);
	dst = packet_u16(b + off + 2);
	if (type == 0x0800 && (src == 67 || src == 68 || dst == 67 || dst == 68))
		p->protocols |= GPON_PACKET_DHCP4;
	if (type == 0x86dd && (src == 546 || src == 547 || dst == 546 || dst == 547))
		p->protocols |= GPON_PACKET_DHCP6;
}

bool gpon_packet_parse(const u8 *frame, unsigned int length,
		       const u16 *special_tpids, unsigned int ntpids,
		       struct gpon_vlan_packet *packet)
{
	struct gpon_vlan_packet p = { 0 };
	unsigned int off = 12;
	u16 type;

	if (!frame || !packet || length < 14 || (ntpids && !special_tpids))
		return false;
	type = packet_u16(frame + off);
	while (packet_tpid(type, special_tpids, ntpids)) {
		if (p.tags == GPON_PACKET_TAGS || length - off < 6)
			return false;
		p.tag[p.tags].tpid = type;
		p.tag[p.tags++].tci = packet_u16(frame + off + 2);
		off += 4;
		type = packet_u16(frame + off);
	}
	p.ether_offset = off;
	p.ethertype = type;
	packet_protocols(&p, frame + off + 2, length - off - 2);
	*packet = p;
	return true;
}

/* Expressions describe upstream output fields as constants, DSCP mappings,
 * or copies of input fields. The same expressions constrain the inverse.
 * A source is a tag index plus one, zero is a constant, three is DSCP. */
enum packet_field { PF_VID, PF_PCP, PF_TPID, PF_DEI, PF_COUNT };
struct packet_expr { u16 value; u8 source; };
struct packet_rule {
	u16 input[2][PF_COUNT];
	u8 constrained[2];
	struct packet_expr output[GPON_PACKET_TAGS][PF_COUNT];
	u8 inputs, outputs, remove, added;
};

static void packet_filter_fields(u16 value[PF_COUNT], u8 *mask,
				 u8 pri, u16 vid, u8 tpid, u16 input_tpid)
{
	value[PF_VID] = vid <= 4094 ? vid : 0;
	value[PF_PCP] = pri <= 7 ? pri : 0;
	value[PF_TPID] = tpid >= 5 ? input_tpid : 0x8100;
	value[PF_DEI] = tpid == 7;
	*mask = (vid <= 4094 ? 1u << PF_VID : 0) |
		(pri <= 7 ? 1u << PF_PCP : 0) |
		(tpid ? 1u << PF_TPID : 0) |
		(tpid >= 6 ? 1u << PF_DEI : 0);
}

static void packet_treat_fields(struct packet_expr e[PF_COUNT], u8 pri, u16 vid,
				 u8 tpid, u16 output_tpid, u8 inputs)
{
	e[PF_VID].source = vid == 4096 ? inputs : vid == 4097 ? 1 : 0;
	e[PF_VID].value = vid;
	e[PF_PCP].source = pri == 8 ? inputs : pri == 9 ? 1 : pri == 10 ? 3 : 0;
	e[PF_PCP].value = pri;
	e[PF_TPID].source = tpid == 0 ? inputs : tpid == 1 ? 1 : 0;
	e[PF_TPID].value = tpid == 4 ? 0x8100 : output_tpid;
	e[PF_DEI].source = (tpid == 0 || tpid == 2) ? inputs :
		(tpid == 1 || tpid == 3) ? 1 : 0;
	e[PF_DEI].value = tpid == 7;
}

static bool packet_rule_decode(const struct gpon_vlan_program *p,
			       const struct gpon_ext_vlan_row *r, struct packet_rule *out)
{
	struct gpon_vlan_rule checked = { 0 };
	unsigned int i, j;

	memset(out, 0, sizeof(*out));
	if (!gpon_ext_vlan_decide(r, p->input_tpid, &checked))
		return false;
	out->inputs = gpon_vlan_tags_matched(&checked.f);
	out->remove = r->t_remove;
	if (out->inputs == 2)
		packet_filter_fields(out->input[0], &out->constrained[0],
			 r->f_out_pri, r->f_out_vid, r->f_out_tpid, p->input_tpid);
	if (out->inputs)
		packet_filter_fields(out->input[out->inputs - 1], &out->constrained[out->inputs - 1],
			 r->f_in_pri, r->f_in_vid, r->f_in_tpid, p->input_tpid);
	for (i = 0; i < out->inputs; i++)
		if ((out->constrained[i] & (1u << PF_TPID)) && out->input[i][PF_TPID] < 0x0600)
			return false;
	if (checked.t.discard)
		return true;
	if (checked.t.outer.written)
		packet_treat_fields(out->output[out->outputs++], r->t_out_pri,
			 r->t_out_vid, r->t_out_tpid, p->output_tpid, out->inputs);
	if (checked.t.inner.written)
		packet_treat_fields(out->output[out->outputs++], r->t_in_pri,
			 r->t_in_vid, r->t_in_tpid, p->output_tpid, out->inputs);
	out->added = out->outputs;
	for (i = r->t_remove; i < out->inputs; i++) {
		for (j = 0; j < PF_COUNT; j++)
			out->output[out->outputs][j].source = i + 1;
		out->outputs++;
	}
	for (i = 0; i < out->outputs; i++)
		if (!out->output[i][PF_TPID].source && out->output[i][PF_TPID].value < 0x0600)
			return false;
	return true;
}

bool gpon_vlan_program_valid(const struct gpon_vlan_program *p)
{
	struct gpon_ext_vlan_row r;
	struct packet_rule rule;
	unsigned int i;

	if (!p || p->rows > GPON_EXT_VLAN_ROWS || p->downstream_mode > 8)
		return false;
	for (i = 0; i < p->rows; i++) {
		if (i && gpon_ext_vlan_key_cmp(p->row[i - 1], p->row[i]) >= 0)
			return false;
		gpon_ext_vlan_row_decode(p->row[i], &r);
		if (!packet_rule_decode(p, &r, &rule))
			return false;
	}
	return true;
}

static u16 packet_tag_field(const struct gpon_packet_tag *tag, unsigned int field)
{
	switch (field) {
	case PF_VID: return tag->tci & 0xfff;
	case PF_PCP: return tag->tci >> 13;
	case PF_TPID: return tag->tpid;
	default: return (tag->tci >> 12) & 1;
	}
}

static struct gpon_packet_tag packet_tag_make(const u16 value[PF_COUNT])
{
	struct gpon_packet_tag tag;

	tag.tpid = value[PF_TPID];
	tag.tci = value[PF_VID] | value[PF_PCP] << 13 | value[PF_DEI] << 12;
	return tag;
}

static bool packet_upper_match(const struct gpon_ext_vlan_row *r, const struct gpon_vlan_packet *p)
{
	return gpon_vlan_etype_matches(r->f_ethertype, p->ethertype) &&
		(!r->f_extended ||
		 (r->f_extended == GPON_VLAN_EXT_DHCP4 && (p->protocols & GPON_PACKET_DHCP4)) ||
		 (r->f_extended == GPON_VLAN_EXT_DHCP6 && (p->protocols & GPON_PACKET_DHCP6)));
}

static bool packet_upstream_match(const struct packet_rule *r, const struct gpon_vlan_packet *p)
{
	unsigned int i, f;

	if (p->tags != r->inputs)
		return false;
	for (i = 0; i < r->inputs; i++)
		for (f = 0; f < PF_COUNT; f++)
			if ((r->constrained[i] & (1u << f)) &&
			    packet_tag_field(&p->tag[i], f) != r->input[i][f])
				return false;
	return true;
}

static void packet_upstream_apply(const struct packet_rule *r,
				  const struct gpon_vlan_program *program, struct gpon_vlan_packet *p)
{
	struct gpon_packet_tag tags[GPON_PACKET_TAGS] = { { 0 } };
	unsigned int i, f;

	for (i = 0; i < r->outputs; i++) {
		u16 value[PF_COUNT];

		for (f = 0; f < PF_COUNT; f++) {
			const struct packet_expr *e = &r->output[i][f];

			value[f] = !e->source ? e->value : e->source == 3 ?
				gpon_vlan_dscp_pbit(program->dscp, p->dscp) :
				packet_tag_field(&p->tag[e->source - 1], f);
		}
		tags[i] = packet_tag_make(value);
	}
	memcpy(p->tag, tags, sizeof(tags));
	p->tags = r->outputs;
}

/* Modes 2/5 match VID and PCP, 3/6 match only VID, 4/7 only PCP.
 * Mode 0 uses VID/PCP/TPID/DEI and forwards unmatched frames: G.988 leaves
 * those two mode-0 decisions to the ONU. Untouched defaults have no DS inverse;
 * a default changed to a real transformation does, including untagged-to-tagged
 * insertion in Table 9.3.13-2. Discard rules have no symmetric operation.
 * Unconstrained lost fields use the lowest legal value; copied fields are
 * recovered from the first output occurrence. This also implements the
 * first-rule choice for overlapping many-to-one mappings. */
static bool packet_downstream(const struct packet_rule *r,
			      const struct gpon_vlan_program *program, u8 mode,
			      struct gpon_vlan_packet *p)
{
	u16 input[2][PF_COUNT];
	u8 recovered[2] = { 0, 0 };
	u8 match = mode == 0 ? 15 : mode == 3 || mode == 6 ? 1u << PF_VID :
		mode == 4 || mode == 7 ? 1u << PF_PCP : (1u << PF_VID) | (1u << PF_PCP);
	unsigned int i, f;

	if (p->tags != r->outputs)
		return false;
	memcpy(input, r->input, sizeof(input));
	for (i = 0; i < r->outputs; i++)
		for (f = 0; f < PF_COUNT; f++) {
			const struct packet_expr *e = &r->output[i][f];
			u16 got = packet_tag_field(&p->tag[i], f);
			u16 want = e->value;
			bool fixed = !e->source || e->source == 3;

			if (e->source == 3)
				want = gpon_vlan_dscp_pbit(program->dscp, p->dscp);
			else if (e->source) {
				unsigned int src = e->source - 1;

				fixed = !!(r->constrained[src] & (1u << f));
				want = r->input[src][f];
				/* Copies take precedence over a surviving tag, matching
				 * Table 9.3.13-2's priority-copy examples. */
				if (!(recovered[src] & (1u << f))) {
					if (!fixed || !(match & (1u << f)))
						input[src][f] = got;
					recovered[src] |= 1u << f;
				}
			}
			if ((match & (1u << f)) && fixed && want != got)
				return false;
		}
	if (mode == 4 || mode == 7) {
		/* PCP-only inverse never inserts, removes, retags or swaps tags.
		 * Restore only priorities on replaced tags with an existing output
		 * counterpart. Tags merely inserted upstream remain unchanged. */
		for (i = 0; i < r->remove; i++) {
			int pos = (int)r->outputs - r->inputs + i;

			if (pos >= 0 && pos < r->added)
				p->tag[pos].tci = (p->tag[pos].tci & 0x1fff) | input[i][PF_PCP] << 13;
		}
		return true;
	}
	for (i = 0; i < r->inputs; i++) {
		/* A field excluded by a VID-only mode passes through
		 * at the corresponding inner-aligned position when one exists.
		 * A newly reconstructed tag without a counterpart uses zero. */
		int pos = (int)r->outputs - r->inputs + i;

		for (f = PF_VID; f <= PF_PCP; f++)
			if (!(match & (1u << f)))
				input[i][f] = pos >= 0 ? packet_tag_field(&p->tag[pos], f) : 0;
	}
	memset(p->tag, 0, sizeof(p->tag));
	for (i = 0; i < r->inputs; i++)
		p->tag[i] = packet_tag_make(input[i]);
	p->tags = r->inputs;
	return true;
}

static enum gpon_packet_result vlan_program_run(const struct gpon_vlan_program *program,
						bool downstream, u8 mode,
						struct gpon_vlan_packet *packet)
{
	struct gpon_ext_vlan_row row;
	struct packet_rule rule;
	unsigned int pass, i;

	if (!program || !packet || program->rows > GPON_EXT_VLAN_ROWS ||
	    program->downstream_mode > 8 || packet->tags > GPON_PACKET_TAGS)
		return GPON_PACKET_INVALID;
	if (downstream && mode == 1)
		return GPON_PACKET_FORWARD;
	if (downstream && mode == 8)
		return GPON_PACKET_DISCARD;
	/* Explicit rules first, even when the untagged default sorts earlier. */
	for (pass = 0; pass < 2; pass++)
		for (i = 0; i < program->rows; i++) {
			gpon_ext_vlan_row_decode(program->row[i], &row);
			if (gpon_ext_vlan_row_is_default(&row) != !!pass)
				continue;
			if (!packet_rule_decode(program, &row, &rule))
				return GPON_PACKET_INVALID;
			if ((!downstream || !mode) && !packet_upper_match(&row, packet))
				continue;
			if (downstream) {
				if (gpon_ext_vlan_row_is_discard(&row))
					continue;
				if (pass && !row.t_remove && row.t_out_pri == 15 && row.t_in_pri == 15)
					continue;
				if (packet_downstream(&rule, program, mode, packet))
					return GPON_PACKET_FORWARD;
			} else if (packet_upstream_match(&rule, packet)) {
				if (gpon_ext_vlan_row_is_discard(&row))
					return GPON_PACKET_DISCARD;
				packet_upstream_apply(&rule, program, packet);
				return GPON_PACKET_FORWARD;
			}
		}
	return downstream && mode <= 4 ?
		GPON_PACKET_FORWARD : GPON_PACKET_DISCARD;
}

enum gpon_packet_result gpon_vlan_program_run(const struct gpon_vlan_program *program,
					      bool downstream, struct gpon_vlan_packet *packet)
{
	return vlan_program_run(program, downstream, program ? program->downstream_mode : 0, packet);
}

/* Reconstruct an upstream input capable of producing the wire tags. This
 * classification step is independent of the configured downstream action. */
enum gpon_packet_result gpon_vlan_program_inverse(const struct gpon_vlan_program *program,
						  struct gpon_vlan_packet *packet)
{
	return vlan_program_run(program, true, 0, packet);
}

bool gpon_legacy_vlan_program_valid(const struct gpon_legacy_vlan_program *p)
{
	return p && p->upstream_mode <= 2 && p->downstream_mode <= 1;
}

enum gpon_packet_result gpon_legacy_vlan_program_run(const struct gpon_legacy_vlan_program *p,
						     bool downstream, struct gpon_vlan_packet *packet)
{
	if (!gpon_legacy_vlan_program_valid(p) || !packet || packet->tags > GPON_PACKET_TAGS)
		return GPON_PACKET_INVALID;
	if (downstream) {
		if (p->downstream_mode && packet->tags) {
			packet->tags--;
			memmove(packet->tag, packet->tag + 1, packet->tags * sizeof(packet->tag[0]));
			memset(&packet->tag[packet->tags], 0, sizeof(packet->tag[0]));
		}
	} else if (p->upstream_mode) {
		if (p->upstream_mode == 1 && packet->tags) {
			/* Overwrite the complete TCI, including PCP and DEI. Existing
			 * TPIDs and any inner tags remain those of the received frame. */
			packet->tag[0].tci = p->tci;
		} else {
			if (packet->tags == GPON_PACKET_TAGS)
				return GPON_PACKET_DISCARD;
			memmove(packet->tag + 1, packet->tag, packet->tags * sizeof(packet->tag[0]));
			packet->tags++;
			packet->tag[0].tpid = 0x8100;
			packet->tag[0].tci = p->tci;
		}
	}
	return GPON_PACKET_FORWARD;
}

bool gpon_packet_write(u8 *frame, unsigned int *length, unsigned int capacity,
		       const struct gpon_vlan_packet *p)
{
	unsigned int off, new_len, i;

	if (!frame || !length || !p || p->tags > GPON_PACKET_TAGS ||
	    *length > capacity || p->ether_offset < 12 ||
	    p->ether_offset > 12 + 4 * GPON_PACKET_TAGS ||
	    (p->ether_offset - 12) % 4 || *length < p->ether_offset + 2)
		return false;
	off = 12 + 4 * p->tags;
	/* Subtract before adding to avoid overflow on a caller-supplied length. */
	if (off > capacity || *length - p->ether_offset > capacity - off)
		return false;
	new_len = *length - p->ether_offset + off;
	if (packet_u16(frame + p->ether_offset) != p->ethertype)
		return false;
	for (i = 0; i < p->tags; i++)
		if (p->tag[i].tpid < 0x0600)
			return false;
	memmove(frame + off, frame + p->ether_offset, *length - p->ether_offset);
	for (i = 0; i < p->tags; i++) {
		frame[12 + 4 * i] = p->tag[i].tpid >> 8;
		frame[13 + 4 * i] = p->tag[i].tpid;
		frame[14 + 4 * i] = p->tag[i].tci >> 8;
		frame[15 + 4 * i] = p->tag[i].tci;
	}
	*length = new_len;
	return true;
}

u8 gpon_packet_priority(const struct gpon_vlan_packet *p,
			const u8 dscp[24], u8 unmarked, u8 default_pbit)
{
	if (p->tags)
		return p->tag[0].tci >> 13;
	return unmarked ? default_pbit : gpon_vlan_dscp_pbit(dscp, p->dscp);
}

enum gpon_packet_result gpon_vlan_admit_packet(const struct gpon_vlan_admit *a,
					      const struct gpon_vlan_packet *p,
					      bool egress, bool destination_known)
{
	/* Entries are literal Table 9.3.11-1 operations. Bit 0 admits untagged,
	 * bits 1..2 select VID/PCP/TCI; upper bits select a/c/g/h/j. */
#define VA_U 1
#define VA_V 2
#define VA_P 4
#define VA_T 6
#define VA_C 8
#define VA_G 16
#define VA_H 24
#define VA_J 32
	static const u8 operations[] = {
		VA_U, VA_C|VA_U, 0,
		VA_H|VA_V|VA_U, VA_H|VA_V, VA_G|VA_V|VA_U, VA_G|VA_V,
		VA_H|VA_P|VA_U, VA_H|VA_P, VA_G|VA_P|VA_U, VA_G|VA_P,
		VA_H|VA_T|VA_U, VA_H|VA_T, VA_G|VA_T|VA_U, VA_G|VA_T,
		VA_H|VA_V|VA_U, VA_H|VA_V, VA_H|VA_P|VA_U, VA_H|VA_P,
		VA_H|VA_T|VA_U, VA_H|VA_T, 0,
		VA_J|VA_V|VA_U, VA_J|VA_V, VA_J|VA_P|VA_U, VA_J|VA_P,
		VA_J|VA_T|VA_U, VA_J|VA_T,
		VA_H|VA_V|VA_U, VA_H|VA_V, VA_H|VA_P|VA_U, VA_H|VA_P,
		VA_H|VA_T|VA_U, VA_H|VA_T,
	};
	u8 op, action;
	u16 mask;
	unsigned int i;
	bool matches = false, pass;

	if (!a || !p || a->n > GPON_VLAN_FILTER_MAX || a->fwd_op >= sizeof(operations))
		return GPON_PACKET_INVALID;
	op = operations[a->fwd_op];
	if (!p->tags)
		return op & VA_U ? GPON_PACKET_FORWARD : GPON_PACKET_DISCARD;
	action = op & 0xf8;
	if (!action)
		return GPON_PACKET_FORWARD;
	if (action == VA_C)
		return GPON_PACKET_DISCARD;
	if (!egress && (action == VA_G || action == VA_J))
		return GPON_PACKET_FORWARD;
	mask = (op & 6) == VA_V ? 0x0fff : (op & 6) == VA_P ? 0xe000 : 0xffff;
	for (i = 0; i < a->n; i++)
		matches |= (a->tci[i] & mask) == (p->tag[0].tci & mask);
	pass = action == VA_G ? !matches : matches;
	if (action == VA_J)
		pass &= destination_known;
	return pass ? GPON_PACKET_FORWARD : GPON_PACKET_DISCARD;
#undef VA_U
#undef VA_V
#undef VA_P
#undef VA_T
#undef VA_C
#undef VA_G
#undef VA_H
#undef VA_J
}
