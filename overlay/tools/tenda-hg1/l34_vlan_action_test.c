// SPDX-License-Identifier: GPL-2.0-only
/* Decode actual flow actions with a simulated TC front end and refusal counter. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <linux/ip.h>
#include <endian.h>

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define htons(x) __builtin_bswap16(x)
#define htonl(x) __builtin_bswap32(x)
#else
#define htons(x) ((uint16_t)(x))
#define htonl(x) ((uint32_t)(x))
#endif
#define ntohl htonl

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define ETH_P_8021Q 0x8100
#define ETH_P_8021AD 0x88a8
#define VLAN_N_VID 4096
enum { FLOW_ACTION_REDIRECT, FLOW_ACTION_MANGLE, FLOW_ACTION_CSUM, FLOW_ACTION_PPPOE_PUSH,
       FLOW_ACTION_VLAN_PUSH, FLOW_ACTION_VLAN_POP };
enum { FLOW_ACT_MANGLE_HDR_TYPE_IP4, FLOW_ACT_MANGLE_HDR_TYPE_TCP,
       FLOW_ACT_MANGLE_HDR_TYPE_UDP, FLOW_ACT_MANGLE_HDR_TYPE_ETH };
enum gpon_flow_refusal { NO_REFUSAL, GPON_FLOW_REF_VLAN_ACTION, GPON_FLOW_REF_ACTION_ID,
       GPON_FLOW_REF_INCOMPLETE, GPON_FLOW_REF_NAT_OFFSET, GPON_FLOW_REF_PORT_SHAPE,
       GPON_FLOW_REF_MANGLE_HTYPE };
struct net_device { int index; };
struct flow_action_entry {
    int id;
    union {
        struct net_device *dev;
        struct { u16 vid, proto; u8 prio; } vlan;
        struct { u16 sid; } pppoe;
        struct { u32 htype, offset, mask, val; } mangle;
    };
};
struct flow_action { int num_entries; struct flow_action_entry entries[6]; };
struct flow_rule { struct flow_action action; };
#define flow_action_for_each(i, fa, a) \
    for ((i) = 0; (i) < (a)->num_entries && ((fa) = &(a)->entries[i]); ++(i))
struct gpon_flow_ops {
    bool wan_vlan, wan_vlan_vid_only;
    void (*note_vlan_action)(void *, bool, u16);
};
struct gpon_flow_offload { const struct gpon_flow_ops *ops; void *sh; };
#include "flow_act.inc"
#include "flow_decode.inc"

struct ledger { unsigned failures; bool downstream; u16 vid; };
static void record_refusal(void *arg, bool ds, u16 vid)
{
    struct ledger *l = arg;
    l->failures++;
    l->downstream = ds;
    l->vid = vid;
}
static void check(struct gpon_flow_ops ops, int kind, unsigned tags,
                  bool ds, u16 protocol, u16 vid, u8 prio, bool pass)
{
    struct ledger ledger = {};
    struct gpon_flow_offload fo = { .ops = &ops, .sh = &ledger };
    struct net_device lower = {}, *out = NULL;
    struct flow_rule rule = {};
    struct flow_action *a = &rule.action;
    struct gpon_flow_act action = {};
    enum gpon_flow_refusal why = NO_REFUSAL;
    a->entries[a->num_entries++] = (struct flow_action_entry){
        .id = FLOW_ACTION_MANGLE, .mangle = { .htype = FLOW_ACT_MANGLE_HDR_TYPE_IP4,
        .offset = ds ? offsetof(struct iphdr, daddr) : offsetof(struct iphdr, saddr),
        .val = htonl(0xc0000201) } };
    a->entries[a->num_entries++] = (struct flow_action_entry){
        .id = FLOW_ACTION_MANGLE, .mangle = { .htype = FLOW_ACT_MANGLE_HDR_TYPE_UDP,
        .mask = ds ? ~htonl(0xffff) : htonl(0xffff), .val = htonl(0x12341234) } };
    if (!ds)
        a->entries[a->num_entries++] = (struct flow_action_entry){
            .id = FLOW_ACTION_PPPOE_PUSH, .pppoe.sid = 33 };
    for (unsigned i = 0; i < tags; ++i)
        a->entries[a->num_entries++] = (struct flow_action_entry){
            .id = kind, .vlan = { .vid = vid, .proto = htons(protocol), .prio = prio } };
    a->entries[a->num_entries++] = (struct flow_action_entry){ .id = FLOW_ACTION_REDIRECT, .dev = &lower };
    int ret = gpon_flow_act_from_tc(&fo, &rule, ds, &action, &out, &why);
    if (pass) {
        assert(ret == 0 && why == NO_REFUSAL && ledger.failures == 0 && out == &lower);
        assert(action.vlan_vid == (!ds && tags ? vid : 0) && action.vlan_pop == (ds && tags));
        assert(action.pppoe_sid == (ds ? 0 : 33));
    } else {
        assert(ret == -EOPNOTSUPP && why == GPON_FLOW_REF_VLAN_ACTION);
        assert(ledger.failures == 1 && ledger.downstream == ds);
        assert(ledger.vid == (kind == FLOW_ACTION_VLAN_PUSH ? vid : 0));
    }
}
int main(void)
{
    struct gpon_flow_ops l34 = {
        #include "l34_vlan_ops.inc"
        .note_vlan_action = record_refusal,
    };
    for (unsigned pcp = 0; pcp < 8; pcp++)
        check(l34, FLOW_ACTION_VLAN_PUSH, 1, false, ETH_P_8021Q, 20, pcp, pcp == 0);
    check(l34, FLOW_ACTION_VLAN_PUSH, 0, false, 0, 0, 0, true);
    check(l34, FLOW_ACTION_VLAN_PUSH, 1, false, ETH_P_8021Q, 4094, 0, true);
    check(l34, FLOW_ACTION_VLAN_PUSH, 1, false, ETH_P_8021Q, 0, 0, false);
    check(l34, FLOW_ACTION_VLAN_PUSH, 1, false, ETH_P_8021Q, 4095, 0, false);
    check(l34, FLOW_ACTION_VLAN_PUSH, 1, false, ETH_P_8021AD, 20, 0, false);
    check(l34, FLOW_ACTION_VLAN_PUSH, 2, false, ETH_P_8021Q, 20, 0, false);
    check(l34, FLOW_ACTION_VLAN_POP, 1, true, 0, 0, 0, true);
    check(l34, FLOW_ACTION_VLAN_POP, 2, true, 0, 0, 0, false);
    check(l34, FLOW_ACTION_VLAN_POP, 1, false, 0, 0, 0, false);
    check(l34, FLOW_ACTION_VLAN_PUSH, 1, true, ETH_P_8021Q, 20, 0, false);
    l34.wan_vlan_vid_only = false;
    check(l34, FLOW_ACTION_VLAN_PUSH, 1, false, ETH_P_8021Q, 20, 6, true);
    l34.wan_vlan = false;
    check(l34, FLOW_ACTION_VLAN_PUSH, 1, false, ETH_P_8021Q, 20, 0, false);
    puts("20 VLAN action scenarios passed");
    return 0;
}
