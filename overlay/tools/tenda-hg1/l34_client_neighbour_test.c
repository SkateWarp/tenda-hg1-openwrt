/* SPDX-License-Identifier: GPL-2.0-only */
/* The production TC callbacks and ARP ownership above mocked Linux and ASIC operations. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define ETH_ALEN 6
#define NUD_VALID 0x80
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define __maybe_unused
#define GPON_FLOW_DECLINED 1
#define L34_RECENT 8
#define L34_NETIF_WAN 0
#define L34_WORDS_L2UC 3
#define L34_WORDS_ARP 2
#define L34_TBL_ARP 13
#define GMAC_PON_PORT 4
#define L34_ARP_VALID_LSP 0
#define L34_ARP_VALID_W 1
#define L2UC_MAC_LSP 0
#define L2UC_SPA_LSP 1
#define L2UC_SPA_W 3
#define L2UC_ARPUSED_LSP 4
#define L2UC_ARPUSED_W 1
#define RTN_UNICAST 1
#define ETH_P_IP 0x800
#define NOTIFY_DONE 0
#define NETEVENT_NEIGH_UPDATE 1
#define IS_ERR(p) ((p) == NULL)
#define PTR_ERR(p) (-ENETUNREACH)
#define pr_warn_ratelimited(...)                                                                   \
    do {                                                                                           \
    } while (0)
#define container_of(p, t, m) ((t *)((char *)(p)-offsetof(t, m)))
#define mutex_lock(p)                                                                              \
    do {                                                                                           \
        assert(!*(p));                                                                             \
        ++*(p);                                                                                    \
    } while (0)
#define mutex_unlock(p)                                                                            \
    do {                                                                                           \
        assert(*(p) == 1);                                                                         \
        --*(p);                                                                                    \
    } while (0)
#define raw_spin_lock_irqsave(p, f)                                                                \
    do {                                                                                           \
        (f) = 0;                                                                                   \
        mutex_lock(p);                                                                             \
    } while (0)
#define raw_spin_unlock_irqrestore(p, f)                                                           \
    do {                                                                                           \
        (void)(f);                                                                                 \
        mutex_unlock(p);                                                                           \
    } while (0)
static u32 wire(u32 v)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(v);
#else
    return v;
#endif
}
#define htonl wire
#define ntohl wire
enum { DEV_PATH_ETHERNET = 1, DEV_PATH_BRIDGE, DEV_PATH_BR_VLAN_KEEP = 0 };
struct list_head {
    int i;
};
struct net_device {
    char name[8];
    int net, ifindex;
    struct {
        struct list_head lower;
    } adj_list;
};
struct flowi4 {
    u32 daddr;
};
struct rtable {
    unsigned int rt_type, rt_uses_gateway;
    struct {
        void *lwtstate;
        struct net_device *dev;
    } dst;
};
struct neighbour {
    int tbl_id;
    int *tbl;
    struct net_device *dev;
    u32 primary_key[1];
    u8 mac[6], dead, nud_state;
};
struct path_elem {
    int type;
    struct net_device *dev;
    struct {
        int vlan_mode;
    } bridge;
};
struct net_device_path_stack {
    int num_paths;
    struct path_elem path[3];
};
struct notifier_block {
    int unused;
};
struct gpon_edge {
    u32 lan_net, lan_ip, wan_ip;
    int lan_ifindex;
    u8 lan_prefix, gw_mac[6];
    u16 wan_vlan, wan_pppoe_sid;
};
struct gpon_flow_key {
    u32 ip_sa, ip_da;
    u16 l4_sport, l4_dport;
    u8 ip_protocol;
};
struct gpon_flow_act {
    bool dmac_valid, nat_is_da;
    u8 gw_dmac[6];
    u16 pppoe_sid, vlan_vid, nat_port;
    u32 nat_addr;
};
struct gpon_flow_ctx {
    struct net_device *idev, *odev;
    bool ds_leg;
};
struct l34_flow {
    bool out_owned, in_owned, neigh_owned;
    u16 hw_index, orig_sport, orig_dport, nat_sport;
    u8 l4proto, egress_netif, nexthop;
    u32 orig_sip, orig_dip, nat_sip;
};
struct l34_offer {
    u32 sip, dip;
    u16 sport, dport;
    u8 proto, ds_leg;
    char iif[8];
};
struct l34_neigh {
    int watch_ifindex;
    u32 ip;
    u16 users, l2idx;
    u8 mac[6];
    bool ready, arp_live, l2_pinned, arp_was_used;
};
struct rtl9602c_l34 {
    void *fo;
    bool ready, retiring, inhibited, provisioned, engine_on;
    int lock, lookup_lock;
    struct gpon_edge edge;
    struct l34_neigh lan_neigh[3];
    struct l34_offer recent_offer[8];
    u8 offer_n, ds_legs, recent_n;
    u16 recent_idx[8];
};
struct rtl9602c_eth {
    struct rtl9602c_l34 l34;
    bool offload_managed;
    struct net_device *ndev, *wan_ndev;
    struct notifier_block l34_neigh_nb;
    int l34_retire_work;
};
struct rtl9602c_l34_priv {
    struct l34_flow f;
    u16 lan_slot;
    bool lan_owned;
    unsigned long last_hit;
};
static struct net_device eth = {.name = "eth", .ifindex = 1}, br = {.name = "br", .ifindex = 2},
                         wan = {.name = "wan", .ifindex = 3};
static struct rtl9602c_eth ep;
static const u32 host = 0xc0a80102, client_net = 0xc0a80100;
static u8 client_mac[6] = {2, 0, 0, 0, 0, 1}, new_mac[6] = {2, 0, 0, 0, 0, 2};
static struct rtable rt;
static struct neighbour peer;
static struct net_device_path_stack lan_path;
static unsigned int rt_refs, arp_refs, rcu_depth, mac_reads;
static int arp_tbl, no_neigh, no_route, change_before_watch, bridge_ports, gated;
static int l2_write_error, arp_write_error, del_error, napt_error, napt_count, hit_reads,
    arp_writes;
static bool data_ready, ingress_isolated;
static bool hg1_vlan_passthrough(void)
{
    return false;
}
static bool hg1_l34_ingress_isolated(void)
{
    return ingress_isolated;
}
static unsigned long jiffies = 90;
static struct gpon_edge offered_edge;
static u32 arp_hw[3][2], l2_hw[3], l2_other[3];
static struct gpon_flow_key key;
static struct gpon_flow_act action;
static struct gpon_flow_ctx ctx;
static int dev_net(const struct net_device *d)
{
    return d->net;
}
static bool net_eq(int a, int b)
{
    return a == b;
}
static bool netif_running(const struct net_device *d)
{
    return d && d->ifindex;
}
static void rcu_read_lock(void)
{
    ++rcu_depth;
}
static void rcu_read_unlock(void)
{
    assert(rcu_depth-- == 1);
}
static struct rtable *ip_route_output_key(int net, const struct flowi4 *f)
{
    assert(net == eth.net && f->daddr == wire(host));
    if (no_route)
        return NULL;
    ++rt_refs;
    return &rt;
}
static void ip_rt_put(struct rtable *r)
{
    assert(r == &rt && rt_refs-- == 1);
}
static struct neighbour *neigh_lookup(int *t, u32 *ip, const struct net_device *d)
{
    assert(t == &arp_tbl && *ip == wire(host) && d == rt.dst.dev);
    if (no_neigh)
        return NULL;
    ++arp_refs;
    return &peer;
}
static void neigh_release(struct neighbour *n)
{
    assert(n == &peer && arp_refs-- == 1);
}
static void neigh_ha_snapshot(char *mac, const struct neighbour *n, struct net_device *d)
{
    assert(d == n->dev);
    if (change_before_watch && ++mac_reads == 2)
        memcpy(peer.mac, new_mac, 6);
    memcpy(mac, n->mac, 6);
}
static bool is_valid_ether_addr(const u8 *mac)
{
    return mac[0] == 2;
}
static bool ether_addr_equal(const u8 *a, const u8 *b)
{
    return !memcmp(a, b, 6);
}
static int dev_fill_forward_path(const struct net_device *d, const u8 *mac,
                                 struct net_device_path_stack *p)
{
    assert(rcu_depth && d == rt.dst.dev && mac[0] == 2);
    *p = lan_path;
    return 0;
}
static struct net_device *netdev_next_lower_dev_rcu(struct net_device *d, struct list_head **it)
{
    static struct list_head pos1, pos2;
    assert(d == &br && rcu_depth);
    if (*it == &d->adj_list.lower) {
        *it = &pos1;
        return &eth;
    }
    if (*it == &pos1 && bridge_ports > 1) {
        *it = &pos2;
        return &wan;
    }
    return NULL;
}
static unsigned int l34_field_get(const u32 *w, unsigned int bit, unsigned int width)
{
    if (bit == L34_ARP_VALID_LSP)
        return w[0] != 0;
    return (w[2] >> bit) & ((1u << width) - 1);
}
static void l34_field_set(u32 *w, unsigned int bit, unsigned int width, unsigned int value)
{
    assert(width == 1);
    w[2] = (w[2] & ~(1u << bit)) | (value << bit);
}
static void l34_mac48_set(u32 *w, unsigned int bit, const u8 *mac)
{
    assert(!bit);
    memcpy(w, mac, 6);
}
static bool l2uc_matches(const u32 *w, const u8 *mac)
{
    return !memcmp(w, mac, 6);
}
static int l2uc_access(struct rtl9602c_l34 *l, unsigned int idx, u32 *w, bool by_mac, bool write)
{
    assert(l->lock);
    if (by_mac) {
        if (!memcmp(l2_hw, w, ETH_ALEN))
            idx = 7;
        else if (!memcmp(l2_other, w, ETH_ALEN))
            idx = 8;
        else
            return -ENOENT;
    }
    assert(idx == 7 || idx == 8);
    u32 *row = idx == 7 ? l2_hw : l2_other;
    if (write) {
        assert(!by_mac);
        if (l2_write_error) {
            --l2_write_error;
            return -EIO;
        }
        memcpy(row, w, 12);
    } else {
        memcpy(w, row, 12);
    }
    return idx;
}
static int l34_tbl_write(struct rtl9602c_l34 *l, unsigned int type, unsigned int idx, const u32 *w,
                         unsigned int n)
{
    assert(l->lock && type == L34_TBL_ARP && idx < 3 && n == 2);
    arp_writes++;
    if (arp_write_error) {
        --arp_write_error;
        return -ETIMEDOUT;
    }
    memcpy(arp_hw[idx], w, 8);
    return 0;
}
static int l34_tbl_read(struct rtl9602c_l34 *l, unsigned int type, unsigned int idx, u32 *w,
                        unsigned int n)
{
    assert(l->lock && type == L34_TBL_ARP && idx < 3 && n == 2);
    memcpy(w, arp_hw[idx], 8);
    return 0;
}
static void l34_arp_encode(u32 *w, u32 ip, int idx)
{
    w[0] = ip;
    w[1] = idx;
}
static bool rtl9602c_l34_programming_blocked(struct rtl9602c_l34 *l)
{
    return l->retiring || l->inhibited;
}
#include "client_tables.inc"
static int l34_refuse(struct rtl9602c_l34 *l, const char *why)
{
    assert(l && *why);
    return -EOPNOTSUPP;
}
#define rtl9602c_pon_call(fn, def) (data_ready)
static int rtl9602c_l34_retire_edge(struct rtl9602c_eth *e)
{
    (void)e;
    return -EAGAIN;
}
static void strscpy(char *dst, const char *src, size_t size)
{
    assert(strlen(src) < size);
    memcpy(dst, src, strlen(src) + 1);
}
static bool rtl9602c_l34_is_lan_side(void *sh, struct net_device *d)
{
    (void)sh;
    return d != &wan;
}
static int read_edge(struct net_device *l, struct net_device *w, u32 ip, struct net_device *odev,
                     const u8 *mac, u16 sid, struct gpon_edge *e, const char **why)
{
    (void)ip;
    (void)why;
    (void)mac;
    assert(l == &eth && w == &wan);
    if (odev != &wan || sid != offered_edge.wan_pppoe_sid)
        return -EOPNOTSUPP;
    *e = offered_edge;
    return 0;
}
#define gpon_edge_read_via read_edge
#define gpon_edge_read_ctag(l, w, ip, o, mac, sid, vid, e, why)                                    \
    read_edge(l, w, ip, o, mac, sid, e, why)
static inline int gpon_flow_wan_vid(const struct gpon_flow_act *a, u16 route, u16 *vid)
{
    if (a->vlan_vid && route && a->vlan_vid != route)
        return -EINVAL;
    *vid = a->vlan_vid ? a->vlan_vid : route;
    return 0;
}
static bool gpon_edge_same(const struct gpon_edge *a, const struct gpon_edge *b)
{
    return !memcmp(a, b, sizeof(*a));
}
#define gpon_edge_same_iface gpon_edge_same
static bool rtl9602c_l34_has_owners(struct rtl9602c_l34 *l)
{
    (void)l;
    return napt_count;
}
static int rtl9602c_l34_program_edge(struct rtl9602c_eth *e, const struct gpon_edge *edge)
{
    e->l34.edge = *edge;
    e->l34.provisioned = e->l34.engine_on = true;
    return 0;
}
static int rtl9602c_l34_flow_add(struct rtl9602c_l34 *l, struct l34_flow *f)
{
    assert(l->lan_neigh[0].users && !l->retiring);
    f->out_owned = f->in_owned = true;
    f->hw_index = 11 + napt_count++;
    return napt_error ? -ETIMEDOUT : 0;
}
static int rtl9602c_l34_flow_del(struct rtl9602c_l34 *l, struct l34_flow *f)
{
    if (f->neigh_owned) {
        int ret;
        mutex_lock(&l->lock);
        ret = l34_neigh_del(l, f);
        mutex_unlock(&l->lock);
        return ret;
    }
    if (f->out_owned || f->in_owned) {
        if (del_error) {
            --del_error;
            return -ETIMEDOUT;
        }
        --napt_count;
        f->out_owned = f->in_owned = false;
    }
    return 0;
}
static int rtl9602c_l34_flow_hit(struct rtl9602c_l34 *l, u16 idx, bool *active)
{
    assert(l && idx >= 11);
    hit_reads++;
    *active = true;
    return 0;
}
static int l34_lookup_set_locked(struct rtl9602c_l34 *l, bool enable)
{
    assert(l->lookup_lock && !enable);
    gated++;
    l->engine_on = false;
    return 0;
}
static void schedule_work(int *w)
{
    assert(!ep.l34.lookup_lock);
    ++*w;
}
static int rtl9602c_l34_close_edge(struct rtl9602c_eth *e)
{
    e->l34.retiring = true;
    e->l34.engine_on = false;
    e->l34.provisioned = false;
    return 0;
}
#include "client_offload.inc"
static void setup(void)
{
    assert(!rt_refs && !arp_refs && !rcu_depth);
    memset(&ep, 0, sizeof(ep));
    ep.offload_managed = true;
    ep.l34.ready = true;
    ep.l34.fo = &ep;
    ep.ndev = &eth;
    ep.wan_ndev = &wan;
    memset(&offered_edge, 0, sizeof(offered_edge));
    offered_edge.lan_net = client_net;
    offered_edge.lan_ip = client_net + 1;
    offered_edge.lan_prefix = 24;
    offered_edge.lan_ifindex = br.ifindex;
    offered_edge.wan_ip = 0xc0000201;
    memcpy(offered_edge.gw_mac, new_mac, 6);
    ep.l34.edge = offered_edge;
    ep.l34.provisioned = ep.l34.engine_on = true;
    key = (struct gpon_flow_key){
        .ip_sa = host, .ip_da = 0xc6336402, .l4_sport = 10000, .l4_dport = 443, .ip_protocol = 6};
    action = (struct gpon_flow_act){
        .dmac_valid = true, .nat_addr = offered_edge.wan_ip, .nat_port = 10000};
    memcpy(action.gw_dmac, offered_edge.gw_mac, 6);
    ctx = (struct gpon_flow_ctx){.idev = &eth, .odev = &wan};
    rt = (struct rtable){.rt_type = RTN_UNICAST, .dst.dev = &br};
    peer = (struct neighbour){
        .tbl = &arp_tbl, .dev = &br, .primary_key = {wire(host)}, .nud_state = NUD_VALID};
    memcpy(peer.mac, client_mac, 6);
    lan_path = (struct net_device_path_stack){
        .num_paths = 2,
        .path = {{.type = DEV_PATH_BRIDGE, .dev = &br}, {.type = DEV_PATH_ETHERNET, .dev = &eth}}};
    memset(arp_hw, 0, sizeof(arp_hw));
    memset(l2_hw, 0, sizeof(l2_hw));
    memcpy(l2_hw, client_mac, 6);
    memset(l2_other, 0, sizeof(l2_other));
    memcpy(l2_other, new_mac, 6);
    bridge_ports = 1;
    data_ready = true;
    ingress_isolated = true;
    rt_refs = arp_refs = rcu_depth = mac_reads = 0;
    no_route = no_neigh = change_before_watch = gated = 0;
    l2_write_error = arp_write_error = del_error = napt_error = napt_count = hit_reads =
        arp_writes = 0;
}
static int install(struct rtl9602c_l34_priv *p, u32 *idx)
{
    int ret = rtl9602c_l34_op_install(&ep, &key, &action, &ctx, p, idx);
    assert(!rt_refs && !arp_refs && !rcu_depth);
    return ret;
}
static void unrelated_reply(void)
{
    struct rtl9602c_l34_priv reply = {};
    struct gpon_flow_ctx ds = {.idev = &wan, .odev = &eth, .ds_leg = true};
    struct gpon_flow_act a = {.dmac_valid = true, .nat_is_da = true, .nat_addr = host};
    u32 idx = 99;
    memcpy(a.gw_dmac, new_mac, 6);
    assert(rtl9602c_l34_op_install(&ep, &key, &a, &ds, &reply, &idx) == GPON_FLOW_DECLINED);
    assert(!idx && !reply.f.neigh_owned && !reply.lan_owned);
    assert(!rtl9602c_l34_op_remove(&ep, 0, &reply));
}
static void two_flows(bool tagged)
{
    struct rtl9602c_l34_priv a = {}, b = {};
    u32 ia, ib;
    unsigned long last;
    setup();
    if (tagged) {
        action.pppoe_sid = offered_edge.wan_pppoe_sid = 44;
        action.vlan_vid = offered_edge.wan_vlan = 500;
        ep.l34.edge = offered_edge;
    }
    unrelated_reply();
    assert(!arp_writes && !napt_count);
    assert(!install(&a, &ia));
    key.l4_sport++;
    assert(!install(&b, &ib));
    assert(ia != ib && a.lan_owned && b.lan_owned && ep.l34.lan_neigh[0].users == 2);
    unrelated_reply();
    assert(arp_writes == 1 && napt_count == 2 && !memcmp(ep.l34.lan_neigh[0].mac, client_mac, 6));
    assert(!rtl9602c_l34_op_stats(&ep, ia, &a, &last) && hit_reads == 1 && last == jiffies);
    assert(!rtl9602c_l34_op_remove(&ep, 999, &a));
    assert(!rtl9602c_l34_op_remove(&ep, 999, &a));
    assert(arp_writes == 1 && napt_count == 1 && ep.l34.lan_neigh[0].users == 1);
    assert(!rtl9602c_l34_op_remove(&ep, ib, &b));
    assert(arp_writes == 2 && !napt_count && !ep.l34.lan_neigh[0].watch_ifindex);
}
static void bad_route(unsigned int which)
{
    struct rtl9602c_l34_priv p = {};
    u32 idx;
    setup();
    switch (which) {
    case 0:
        no_route = 1;
        break;
    case 1:
        rt.rt_type = 0;
        break;
    case 2:
        rt.rt_uses_gateway = 1;
        break;
    case 3:
        rt.dst.lwtstate = &eth;
        break;
    case 4:
        rt.dst.dev = &wan;
        break;
    case 5:
        no_neigh = 1;
        break;
    case 6:
        peer.nud_state = 0;
        break;
    case 7:
        peer.dead = 1;
        break;
    case 8:
        lan_path.path[1].dev = &wan;
        break;
    case 9:
        lan_path.path[0].bridge.vlan_mode = 2;
        break;
    case 10:
        bridge_ports = 2;
        break;
    case 11:
        ctx.idev = &wan;
        break;
    case 12:
        key.ip_sa = 0xc0a80202;
        break;
    case 13:
        key.ip_sa = client_net + 1;
        break;
    case 14:
        memset(l2_hw, 0, sizeof(l2_hw));
        break;
    case 15:
        peer.mac[0] = 1;
        break;
    case 16:
        lan_path.num_paths = 0;
        break;
    }
    assert(install(&p, &idx) < 0 && !p.lan_owned && !napt_count && !arp_writes);
    assert(!rtl9602c_l34_op_remove(&ep, 123, &p));
}
static void uncertain_write(unsigned int which)
{
    struct rtl9602c_l34_priv p = {};
    u32 idx;
    setup();
    if (which == 0)
        l2_write_error = 1;
    if (which == 1)
        arp_write_error = 1;
    if (which == 2)
        napt_error = 1;
    if (which == 3)
        change_before_watch = 1;
    assert(install(&p, &idx) < 0 && p.lan_owned && ep.l34.lan_neigh[0].users == 1);
    if (which == 2) {
        del_error = 1;
        assert(rtl9602c_l34_op_remove(&ep, 0, &p) == -ETIMEDOUT);
        assert(p.lan_owned && p.f.out_owned && arp_hw[0][0] == host);
        assert(ep.l34.retiring && !ep.l34.engine_on && ep.l34_retire_work == 1);
        arp_write_error = 1;
        assert(rtl9602c_l34_op_remove(&ep, 0, &p) == -ETIMEDOUT);
        assert(p.lan_owned && !p.f.out_owned && ep.l34.lan_neigh[0].watch_ifindex);
    }
    assert(!rtl9602c_l34_op_remove(&ep, 0, &p));
    assert(!rtl9602c_l34_op_remove(&ep, 0, &p));
    assert(!p.lan_owned && !napt_count && !ep.l34.lan_neigh[0].users && !arp_hw[0][0]);
}
static void neighbor_event(unsigned int which)
{
    struct rtl9602c_l34_priv p = {}, new = {};
    u32 ix;
    setup();
    assert(!install(&p, &ix));
    switch (which) {
    case 0:
        peer.dead = 1;
        break;
    case 1:
        peer.nud_state = 0;
        break;
    case 2:
        memcpy(peer.mac, new_mac, 6);
        assert(install(&new, &ix) == -ESTALE && !new.lan_owned &&arp_writes == 1);
        break;
    case 3:
        break; /* NUD refresh, same MAC */
    case 4:
        peer.primary_key[0] = wire(host + 5);
        peer.dead = 1;
        break;
    case 5:
        peer.dev = &wan;
        peer.dead = 1;
        break;
    case 6:
        peer.tbl = NULL;
        peer.dead = 1;
        break;
    }
    rtl9602c_l34_neigh_event(&ep.l34_neigh_nb, NETEVENT_NEIGH_UPDATE, &peer);
    assert((which < 3) == ep.l34.retiring && (which < 3) == !!gated);
    assert((which < 3) == !!ep.l34_retire_work);
    assert(!rtl9602c_l34_op_remove(&ep, ix, &p));
}
static void legacy_reply(void)
{
    struct rtl9602c_l34_priv p = {};
    u32 ix;
    unsigned long last;
    setup();
    ep.offload_managed = false;
    ctx = (struct gpon_flow_ctx){.idev = &wan, .odev = &eth, .ds_leg = true};
    action.nat_is_da = true;
    action.nat_addr = host;
    memcpy(action.gw_dmac, client_mac, 6);
    assert(!install(&p, &ix) && p.f.neigh_owned && !p.lan_owned &&
           !ep.l34.lan_neigh[0].watch_ifindex);
    assert(!rtl9602c_l34_op_stats(&ep, ix, &p, &last) && !hit_reads && last == jiffies);
    assert(!rtl9602c_l34_op_remove(&ep, ix, &p) && !p.f.neigh_owned);
}
int main(void)
{
    struct rtl9602c_l34_priv bridge = {}, direct = {};
    u32 idx;
    setup();
    ctx.idev = &br;
    assert(!install(&bridge, &idx));
    assert(!rtl9602c_l34_op_remove(&ep, idx, &bridge));
    setup();
    rt.dst.dev = peer.dev = &eth;
    offered_edge.lan_ifindex = ep.l34.edge.lan_ifindex = eth.ifindex;
    lan_path.num_paths = 1;
    lan_path.path[0] = (struct path_elem){.type = DEV_PATH_ETHERNET, .dev = &eth};
    /* Model the shipping capability before testing a qualified backend. */
    ingress_isolated = false;
    assert(install(&direct, &idx) == -EOPNOTSUPP);
    assert(!napt_count && !arp_writes);
    ingress_isolated = true;
    assert(!install(&direct, &idx));
    assert(!rtl9602c_l34_op_remove(&ep, idx, &direct));
    two_flows(false);
    two_flows(true);
    for (unsigned int i = 0; i < 17; i++)
        bad_route(i);
    for (unsigned int i = 0; i < 4; i++)
        uncertain_write(i);
    for (unsigned int i = 0; i < 7; i++)
        neighbor_event(i);
    legacy_reply();
    puts("34 managed and legacy client neighbour scenarios passed");
    return 0;
}
