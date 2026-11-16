/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GPON_OMCI_PACKET_H
#define GPON_OMCI_PACKET_H

#include "gpon_omci_vlan.h"

/* G.988 permits two incoming tags and adding two without removing either.
 * Four tags therefore also have to be representable on the return path. */
#define GPON_PACKET_TAGS 4
#define GPON_PACKET_IP 1
#define GPON_PACKET_DHCP4 2
#define GPON_PACKET_DHCP6 4

struct gpon_packet_tag {
	u16 tpid, tci;
};

struct gpon_vlan_packet {
	struct gpon_packet_tag tag[GPON_PACKET_TAGS];
	unsigned int ether_offset; /* original buffer, never changed by treatment */
	u16 ethertype;
	u8 tags, dscp, protocols;
};

/* Immutable copy of one ME 171. No pointer into the changing MIB is retained.
 * rows[] uses the same unique, sorted eight-octet keys as OMCI Get Next. */
struct gpon_vlan_program {
	u16 inst, input_tpid, output_tpid;
	u8 downstream_mode, rows;
	u8 dscp[24];
	u8 row[GPON_EXT_VLAN_ROWS][GPON_EXT_VLAN_ROW_LEN];
};

/* ME 78, G.988 9.3.12. Its association codes and downstream operation
 * differ from ME 171; retain a separate, bounded immutable program. */
struct gpon_legacy_vlan_program {
	u16 inst, tci;
	u8 upstream_mode, downstream_mode;
};

enum gpon_packet_result {
	GPON_PACKET_FORWARD,
	GPON_PACKET_DISCARD,
	GPON_PACKET_INVALID,
};

/* Parsing and treatment do not write packet bytes. A caller can evaluate
 * complete service paths before selecting one and committing its tags.
 * Ethernet input includes the MAC header, and excludes the Ethernet FCS.
 * All failures leave the caller's output/packet/buffer unchanged. */
bool gpon_packet_parse(const u8 *frame, unsigned int length,
		       const u16 *special_tpids, unsigned int ntpids,
		       struct gpon_vlan_packet *packet);
bool gpon_vlan_program_valid(const struct gpon_vlan_program *program);
/* The program must have passed gpon_vlan_program_valid() before publication. */
enum gpon_packet_result gpon_vlan_program_run(const struct gpon_vlan_program *program,
					      bool downstream, struct gpon_vlan_packet *packet);
enum gpon_packet_result gpon_vlan_program_inverse(const struct gpon_vlan_program *program,
						  struct gpon_vlan_packet *packet);
bool gpon_legacy_vlan_program_valid(const struct gpon_legacy_vlan_program *program);
enum gpon_packet_result gpon_legacy_vlan_program_run(const struct gpon_legacy_vlan_program *program,
						     bool downstream, struct gpon_vlan_packet *packet);
bool gpon_packet_write(u8 *frame, unsigned int *length, unsigned int capacity,
		       const struct gpon_vlan_packet *packet);
u8 gpon_packet_priority(const struct gpon_vlan_packet *packet,
			const u8 dscp[24], u8 unmarked, u8 default_pbit);
/* ME 84, G.988 9.3.11. Egress action j also requires a known destination in
 * the bridge's FDB. A caller without that evidence must pass false. */
enum gpon_packet_result gpon_vlan_admit_packet(const struct gpon_vlan_admit *filter,
					      const struct gpon_vlan_packet *packet,
					      bool egress, bool destination_known);

#endif
