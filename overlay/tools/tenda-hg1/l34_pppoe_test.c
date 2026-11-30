/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef u16 __be16;
typedef u32 __be32;

#define ETH_ALEN 6
#define IS_ENABLED(x) (x)
#define CONFIG_VLAN_8021Q 1
#define ETH_P_8021Q 0x8100
#define ETH_P_PPP_SES 0x8864
#define VLAN_N_VID 4096
#define ARPHRD_PPP 512
#define RT_SCOPE_UNIVERSE 0
#define AF_UNSPEC 0
#define AF_INET 2
#define NUD_VALID 0x80
enum { RTN_UNICAST=1, RTN_LOCAL=2, RTN_BROADCAST=3, RTN_MULTICAST=5 };
#define __force
#define READ_ONCE(x) (x)
#define IS_ERR(x) ((x) == NULL)
#define PTR_ERR(x) (-ENETUNREACH)

static u32 ntohl(u32 value)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(value);
#else
    return value;
#endif
}
#define htonl ntohl

static u16 htons(u16 value)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap16(value);
#else
    return value;
#endif
}

struct in_ifaddr { __be32 ifa_local, ifa_address; u8 ifa_prefixlen, ifa_scope; };
struct in_device { struct in_ifaddr *addr; };
struct net_device {
    unsigned int type, mtu;
    int ifindex;
    bool running;
    u16 vlan, vlan_proto;
    unsigned int nr_egress_mappings, nr_ingress_mappings;
    u8 dev_addr[ETH_ALEN];
    struct in_device *in;
    struct net_device *master, *real_dev;
};
struct neighbour { unsigned int nud_state; u8 mac[ETH_ALEN]; };
struct flowi4 { __be32 daddr; };
struct dst_entry { struct net_device *dev; void *lwtstate; unsigned int forward_mtu; };
struct rtable {
    struct dst_entry dst;
    unsigned int rt_type, rt_gw_family;
    __be32 gateway;
};
enum { DEV_PATH_ETHERNET, DEV_PATH_VLAN, DEV_PATH_PPPOE, DEV_PATH_OTHER };
struct net_device_path {
    unsigned int type;
    const struct net_device *dev;
    struct { u16 id; __be16 proto; u8 h_dest[ETH_ALEN]; } encap;
};
struct net_device_path_stack { int num_paths; struct net_device_path path[5]; };

static struct rtable route;
static struct net_device_path_stack path;
static struct neighbour neighbour;
static unsigned int rcu_depth, refs, neighbour_reads, path_reads;
static bool route_error, path_error;

static struct net_device *netdev_master_upper_dev_get_rcu(struct net_device *dev)
{
    assert(rcu_depth);
    return dev->master;
}
static struct in_device *__in_dev_get_rcu(struct net_device *dev)
{
    assert(rcu_depth);
    return dev->in;
}
#define in_dev_for_each_ifa_rcu(ifa, in) for ((ifa) = (in)->addr; (ifa); (ifa) = NULL)
static bool is_vlan_dev(const struct net_device *dev) { return dev->real_dev != NULL; }
static u16 vlan_dev_vlan_id(const struct net_device *dev) { return dev->vlan; }
static struct net_device *vlan_dev_real_dev(const struct net_device *dev)
{
    struct net_device *lower = dev->real_dev;
    while (is_vlan_dev(lower))
        lower = lower->real_dev;
    return lower;
}
static __be16 vlan_dev_vlan_proto(const struct net_device *dev) { return htons(dev->vlan_proto); }
#define vlan_dev_priv(dev) (dev)
static bool netif_running(const struct net_device *dev) { return dev->running; }
static struct net_device *dev_net(struct net_device *dev) { return dev; }
static struct neighbour *__ipv4_neigh_lookup_noref(struct net_device *dev, u32 address)
{
    assert(rcu_depth && dev && address);
    neighbour_reads++;
    return &neighbour;
}
static void neigh_ha_snapshot(char *mac, struct neighbour *n, struct net_device *dev)
{
    assert(dev);
    memcpy(mac, n->mac, ETH_ALEN);
}
static bool is_valid_ether_addr(const u8 *mac)
{
    return !(mac[0] & 1) && memcmp(mac, (const u8[ETH_ALEN]){0}, ETH_ALEN);
}
static bool ether_addr_equal(const u8 *a, const u8 *b) { return !memcmp(a, b, ETH_ALEN); }
static void ether_addr_copy(u8 *a, const u8 *b) { memcpy(a, b, ETH_ALEN); }
static void rcu_read_lock(void) { assert(!rcu_depth++); }
static void rcu_read_unlock(void) { assert(rcu_depth-- == 1 && !refs); }
static struct rtable *ip_route_output_key(struct net_device *net, struct flowi4 *flow)
{
    assert(rcu_depth && net && flow->daddr);
    if (route_error)
        return NULL;
    refs++;
    return &route;
}
static inline unsigned int ip_dst_mtu_maybe_forward(const struct dst_entry *dst, bool forwarded)
{
    assert(dst == &route.dst && forwarded && rcu_depth && refs);
    return dst->forward_mtu ? dst->forward_mtu : dst->dev->mtu;
}
static void ip_rt_put(struct rtable *rt) { assert(rt == &route && refs-- == 1); }
static __be32 rt_nexthop(struct rtable *rt, __be32 dst)
{
    return rt->rt_gw_family == AF_INET ? rt->gateway : dst;
}
static int dev_fill_forward_path(const struct net_device *dev, const u8 *mac,
                                 struct net_device_path_stack *result)
{
    assert(rcu_depth && dev && mac);
    path_reads++;
    if (path_error)
        return -ENODEV;
    *result = path;
    return 0;
}

#include "pppoe_edge.inc"

static const char *why;
static struct in_ifaddr wan_addr, lan_addr;
static struct in_device wan_in = { &wan_addr }, lan_in = { &lan_addr };
static struct net_device wan = {
    .mtu = 1500, .ifindex = 3, .running = true, .dev_addr = { 2, 0, 0, 0, 0, 1 },
};
static struct net_device vlan = {
    .mtu = 1500, .ifindex = 4, .running = true, .vlan = 20,
    .real_dev = &wan, .dev_addr = { 2, 0, 0, 0, 0, 2 },
};
static struct net_device ppp = {
    .type = ARPHRD_PPP, .running = true, .ifindex = 5, .mtu = 1492, .in = &wan_in,
};
static struct net_device bridge = {
    .in = &lan_in, .ifindex = 6, .running = true, .dev_addr = { 2, 0, 0, 0, 0, 3 },
};
static struct net_device lan = { .master = &bridge, .ifindex = 2, .running = true };
static const u8 ac[ETH_ALEN] = { 2, 0x12, 0x34, 0x56, 0x78, 0x90 };
static const u8 other_ac[ETH_ALEN] = { 2, 0x12, 0x34, 0x56, 0x78, 0x91 };

static void fixture(bool tagged)
{
    wan_addr = (struct in_ifaddr) { htonl(0xc633642a), htonl(0xc6336401), 32, 0 };
    lan_addr = (struct in_ifaddr) { htonl(0xc0000201), htonl(0xc0000201), 24, 0 };
    vlan.vlan = 20;
    vlan.vlan_proto = ETH_P_8021Q;
    vlan.nr_egress_mappings = vlan.nr_ingress_mappings = 0;
    vlan.real_dev = &wan;
    ppp.running = true;
    wan.running = vlan.running = lan.running = bridge.running = true;
    ppp.ifindex = 5;
    ppp.in = &wan_in;
    route = (struct rtable) { .dst.dev = &ppp, .rt_type = RTN_UNICAST, .rt_gw_family = AF_UNSPEC };
    path = (struct net_device_path_stack) { .num_paths = tagged ? 3 : 2 };
    path.path[0] = (struct net_device_path) {
        .type = DEV_PATH_PPPOE, .dev = &ppp, .encap = { .id = 0xa1b2, .proto = htons(ETH_P_PPP_SES) },
    };
    ether_addr_copy(path.path[0].encap.h_dest, ac);
    if (tagged)
        path.path[1] = (struct net_device_path) {
            .type = DEV_PATH_VLAN, .dev = &vlan, .encap = { .id = 20, .proto = htons(ETH_P_8021Q) },
        };
    path.path[path.num_paths - 1] = (struct net_device_path) { .type = DEV_PATH_ETHERNET, .dev = &wan };
    route_error = path_error = false;
}

static void accepted_paths(void)
{
    for (unsigned int tagged = 0; tagged < 2; tagged++) {
        struct gpon_edge first, second;

        fixture(tagged);
        unsigned int reads = neighbour_reads;
        assert(!gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b2, &first, &why));
        assert(!gpon_edge_read_via(&lan, &wan, 0xcb007109, &wan, ac, 0xa1b2, &second, &why));
        assert(gpon_edge_same(&first, &second));
        assert(first.gw_ip == 0xc6336401 && first.wan_ip == 0xc633642a);
        assert(first.wan_mtu == 1492 && first.wan_pppoe_sid == 0xa1b2);
        assert(first.wan_vlan == (tagged ? 20 : 0) && first.lan_net == 0xc0000200);
        assert(first.wan_ifindex == 5 && first.lan_ifindex == 6);
        assert(first.wan_lower_ifindex == (tagged ? 4 : 3));
        assert(ether_addr_equal(first.wan_mac, tagged ? vlan.dev_addr : wan.dev_addr));
        assert(ether_addr_equal(first.gw_mac, ac) && neighbour_reads == reads);
        ppp.ifindex = 7;
        assert(!gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b2, &second, &why));
        assert(!gpon_edge_same_iface(&first, &second));
        ppp.ifindex = 5;
        path.path[0].encap.id = 0xa1b3;
        assert(gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b2, &second, &why) == -EOPNOTSUPP);
        assert(!gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b3, &second, &why));
        assert(!gpon_edge_same_iface(&first, &second) && first.wan_ip == second.wan_ip);
        ether_addr_copy(path.path[0].encap.h_dest, other_ac);
        assert(gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b3, &second, &why) == -EOPNOTSUPP);
        assert(!gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, other_ac, 0xa1b3, &second, &why));
        assert(ether_addr_equal(second.gw_mac, other_ac));
    }
}

static void refused_paths(void)
{
    struct gpon_edge edge;

    for (unsigned int which = 0; which < 16; which++) {
        int error = -EOPNOTSUPP;

        fixture(true);
        switch (which) {
        case 0: path_error = true; break;
        case 1: path.num_paths = 4; break;
        case 2: path.num_paths = 1; break;
        case 3: path.path[0].type = DEV_PATH_OTHER; break;
        case 4: path.path[0].encap.proto = htons(0x8863); break;
        case 5: path.path[2].dev = &lan; break;
        case 6: path.path[1].encap.proto = htons(0x88a8); break;
        case 7: path.path[1].encap.id = 0; break;
        case 8: path.path[1].encap.id = 4095; break;
        case 9: ppp.running = false; error = -EAGAIN; break;
        case 10: ppp.in = NULL; break;
        case 11: wan_addr.ifa_address = 0; break;
        case 12: path.path[1].dev = NULL; break;
        case 13: vlan.running = false; break;
        case 14: wan.running = false; error = -EAGAIN; break;
        case 15: bridge.running = false; error = -EAGAIN; break;
        }
        assert(gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b2, &edge, &why) == error);
        assert(!refs && !rcu_depth && *why);
    }
    fixture(true);
    assert(gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, NULL, 0xa1b2, &edge, &why) == -EOPNOTSUPP);
    assert(gpon_edge_read_via(&lan, &wan, 0xcb007108, &lan, ac, 0xa1b2, &edge, &why) == -EOPNOTSUPP);
    assert(gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, ac, 0, &edge, &why) == -EOPNOTSUPP);
    route_error = true;
    assert(gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b2, &edge, &why) == -ENETUNREACH);
}

static void ethernet_route(void)
{
    struct gpon_edge first, second;

    fixture(false);
    route.dst.dev = &vlan;
    vlan.in = &wan_in;
    neighbour.nud_state = NUD_VALID;
    ether_addr_copy(neighbour.mac, ac);
    unsigned int reads = path_reads;
    assert(!gpon_edge_read(&lan, &wan, 0xcb007108, &first, &why));
    assert(!gpon_edge_read(&lan, &wan, 0xcb007109, &second, &why));
    assert(first.gw_ip == 0xcb007108 && second.gw_ip == 0xcb007109);
    assert(first.wan_vlan == 20 && first.wan_pppoe_sid == 0 && first.wan_mtu == 1500);
    assert(gpon_edge_same_iface(&first, &second) && !gpon_edge_same(&first, &second));
    assert(path_reads == reads);
}

static void ctag_routes(void)
{
    struct gpon_edge edge;
    struct net_device outer = { .real_dev = &wan, .vlan = 400, .vlan_proto = 0x88a8 };
    for (unsigned int tagged = 0; tagged < 2; tagged++) {
        fixture(tagged);
        assert(!gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b2,
                                    tagged ? 20 : 0, &edge, &why));
        assert(gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b2,
                                   tagged ? 0 : 20, &edge, &why) == -EOPNOTSUPP);
    }
    for (unsigned int which = 0; which < 8; which++) {
        fixture(true);
        switch (which) {
        case 0: vlan.vlan_proto = 0x88a8; break;
        case 1: vlan.vlan = 0; break;
        case 2: vlan.vlan = 4095; break;
        case 3: vlan.real_dev = &outer; break;
        case 4: vlan.nr_egress_mappings = 1; break;
        case 5: vlan.nr_ingress_mappings = 1; break;
        case 6: vlan.vlan = 21; break;
        case 7: path.num_paths = 4; break;
        }
        assert(gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &wan, ac, 0xa1b2, 20, &edge, &why) == -EOPNOTSUPP);
        if (which >= 6) continue;
        route.dst.dev = &vlan;
        vlan.in = &wan_in;
        assert(gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &vlan, ac, 0, 0, &edge, &why) == -EOPNOTSUPP);
        assert(gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &wan, ac, 0, vlan.vlan, &edge, &why) == -EOPNOTSUPP);
        assert(!gpon_edge_read_via(&lan, &wan, 0xcb007108, &wan, ac, 0, &edge, &why));
    }
    fixture(false);
    route.dst.dev = &wan;
    wan.in = &wan_in;
    assert(!gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &wan, ac, 0, 0, &edge, &why));
    assert(gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &wan, ac, 0, 20, &edge, &why) == -EOPNOTSUPP);
    route.dst.dev = &vlan;
    vlan.in = &wan_in;
    assert(!gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &vlan, ac, 0, 0, &edge, &why));
    assert(!gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &wan, ac, 0, 20, &edge, &why));
    assert(gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &wan, ac, 0, 0, &edge, &why) == -EOPNOTSUPP);
    assert(gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &vlan, ac, 0, 20, &edge, &why) == -EOPNOTSUPP);
    assert(gpon_edge_read_ctag(&lan, &wan, 0xcb007108, &lan, ac, 0, 0, &edge, &why) == -EOPNOTSUPP);
}

static void route_treatments(void)
{
    for (unsigned int pppoe = 0; pppoe <= 1; pppoe++) {
        struct gpon_edge edge;
        unsigned int sid = pppoe ? 0xa1b2 : 0;
        struct net_device *redirect = pppoe ? &wan : &vlan;

        fixture(true);
        if (!pppoe) {
            route.dst.dev = &vlan;
            vlan.in = &wan_in;
            neighbour.nud_state = NUD_VALID;
            ether_addr_copy(neighbour.mac, ac);
        }
        for (unsigned int test = 0; test < 8; test++) {
            bool plain = test < 2;
            unsigned int path_before = path_reads, arp_before = neighbour_reads;
            route.rt_type = RTN_UNICAST;
            route.dst.lwtstate = NULL;
            route.dst.forward_mtu = 0;
            switch (test) {
            case 1: route.dst.forward_mtu = route.dst.dev->mtu; break;
            case 2: route.rt_type = RTN_LOCAL; break;
            case 3: route.rt_type = RTN_BROADCAST; break;
            case 4: route.rt_type = RTN_MULTICAST; break;
            case 5: route.dst.lwtstate = &route; break;
            case 6: route.dst.forward_mtu = 1280; break;
            case 7: route.dst.forward_mtu = route.dst.dev->mtu + 1; break;
            }
            int rc = gpon_edge_read_ctag(&lan, &wan, 0xcb007108, redirect, ac,
                                         sid, pppoe ? 20 : 0, &edge, &why);
            assert(rc == (plain ? 0 : -EOPNOTSUPP));
            if (!plain) {
                assert(path_reads == path_before && neighbour_reads == arp_before);
                assert(!refs && !rcu_depth);
            }
        }
    }
}

int main(void)
{
    accepted_paths();
    refused_paths();
    ethernet_route();
    ctag_routes();
    route_treatments();
    assert(!refs && !rcu_depth);
    puts("PASS: live PPPoE edge, VLAN and source MAC, IPCP peer, redial, IPoE next hop, 802.1Q/802.1ad/QinQ/priority and route treatment admission");
    return 0;
}
