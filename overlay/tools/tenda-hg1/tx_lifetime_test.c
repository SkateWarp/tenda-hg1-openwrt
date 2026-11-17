/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual NIC functions; modeled DMA ownership and stack calls. No MMIO timing
 * or switch/PON-pipeline completion is claimed by this component laboratory. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include "luna_gmac_logic.h"
#include "rtl9602c_l34_logic.h"
#include "gpon_omci_runtime.h"

#define BIT(n) (1u << (n))
#define D_OWN BIT(31)
#define D_EOR BIT(30)
#define D_FS BIT(29)
#define D_LS BIT(28)
#define D_IPCS BIT(27)
#define D_TXCRC BIT(23)
#define TXD_LEN_MASK 0x1ffff
#define TXD0_OMCI_KEEP_DISLRN_PSEL 0x02240000u
#define DMA_TO_DEVICE 0
#define DMA_BUS_WINDOW 0x20000000u
#define ETH_ZLEN 60
#define RX_BUF_SIZE 2048
#define LUNA_TX_NO_FLOW 0xff
#define OMCI_RESV 2
#define LUNA_OMCI_RESV 2
#define GPON_VLAN_TX 1
#define R_IO_CMD 0x1434
#define TX_CPUTAG 0
#define NETDEV_TX_OK 0
#define NETDEV_TX_BUSY 1
#define print_hex_dump(...) ((void)0)
#define netdev_info(...) ((void)0)
#define min_t(t,a,b) ((t)(a)<(t)(b)?(t)(a):(t)(b))
typedef unsigned long dma_addr_t;
typedef int netdev_tx_t;

static unsigned assertions, scenarios;
#define CHECK(x) do { assertions++; assert(x); } while (0)
struct net_device {
    struct { unsigned tx_dropped, tx_packets, tx_bytes; } stats;
    void *priv; bool stopped;
};
struct sk_buff { u8 bytes[RX_BUF_SIZE], *data; unsigned len, headlen, capacity, ip_summed; bool nonlinear, freed, vlan_present; };
struct tx_desc { u32 opts1, addr, opts2, opts3, opts4; };
struct sw_map { unsigned pon_port; };
struct chip { const struct sw_map *sw_map; };
struct rtl9602c_eth {
    struct tx_desc *tx_ring;
    struct sk_buff *tx_skb[TX_RING_SIZE];
    dma_addr_t tx_buf_dma[TX_RING_SIZE];
    unsigned tx_buf_len[TX_RING_SIZE];
    u8 tx_gp_flow[TX_RING_SIZE];
    void *tx_buf[TX_RING_SIZE];
    unsigned tx_head, tx_dirty, tx_rot, tx_dumped, dbg_omci_tx, dbg_omci_tx_drop, omci_sid;
    bool terminal, closing, in_recovery, rx_binding_required;
    unsigned tx_lock;
    void *dev;
    struct net_device *ndev;
    const struct chip *c;
};
#define luna_eth rtl9602c_eth
static struct rtl9602c_eth ep;
static struct net_device lan, wan;
static struct rtl9602c_eth *ep_ptr = &ep;
static struct tx_desc ring[TX_RING_SIZE];
static struct sk_buff packets[8];
static u8 copy_buf[8][RX_BUF_SIZE];
static const struct sw_map map = {2};
static const struct chip chip = {&map};
static unsigned lock_depth, maps, unmaps, active_maps, selected, consumed, barriers, reads;
static unsigned tx_dump, kicks;
static u8 selected_flow;
static bool ready, map_fail, pad_fail, linear_fail, change_at_lock, close_at_lock, terminal_at_lock;
static bool txgo_xmit = true;
static void *mapped_ptr[32];
static unsigned mapped_len[32];
static bool mapped_active[32];

static void lock(void)
{
    CHECK(!lock_depth); lock_depth = 1;
    if (change_at_lock) { selected_flow = 9; change_at_lock = false; }
    if (close_at_lock) { ready = false; close_at_lock = false; }
    if (terminal_at_lock) { ep.terminal = true; terminal_at_lock = false; }
}
static void unlock(void) { CHECK(lock_depth == 1); lock_depth = 0; }
#define spin_lock_irqsave(ptr,flags) do { (flags)=0; lock(); } while (0)
#define spin_unlock_irqrestore(ptr,flags) do { (void)(flags); unlock(); } while (0)
static u32 read_once(const u32 *p) { CHECK(lock_depth); reads++; return *p; }
#define READ_ONCE(x) (sizeof(x)==sizeof(u32) ? (__typeof__(x))read_once((const u32 *)&(x)) : (x))
static void dma_rmb(void) { CHECK(lock_depth); barriers++; }
static void wmb(void) { CHECK(lock_depth); }
static void *netdev_priv(struct net_device *d) { return d->priv; }
static bool netif_queue_stopped(struct net_device *d) { return d->stopped; }
static void netif_wake_queue(struct net_device *d) { d->stopped = false; }
static void netif_stop_queue(struct net_device *d) { d->stopped = true; }
static void dev_kfree_skb_any(struct sk_buff *s) { CHECK(s && !s->freed); s->freed = true; consumed++; }
static void dev_consume_skb_any(struct sk_buff *s) { dev_kfree_skb_any(s); }
static int skb_linearize(struct sk_buff *s)
{
    if (linear_fail) return -ENOMEM;
    s->nonlinear = false; s->headlen = s->len; return 0;
}
static int skb_padto(struct sk_buff *s, unsigned n)
{
    if (pad_fail) { dev_kfree_skb_any(s); return -ENOMEM; }
    if (s->len < n) memset(s->data+s->len, 0, n-s->len);
    return 0;
}
static int skb_put_padto(struct sk_buff *s, unsigned n)
{
    if (skb_padto(s,n)) return -ENOMEM;
    if (s->len < n) s->len = n;
    s->headlen = s->len; return 0;
}
static bool skb_is_nonlinear(struct sk_buff *s) { return s->nonlinear; }
static unsigned skb_headlen(struct sk_buff *s) { return s->headlen; }
static int skb_copy_bits(struct sk_buff *s, unsigned off, void *dst, unsigned n)
{ CHECK(off+n <= s->len); memcpy(dst,s->data+off,n); return 0; }
static bool luna_gpon_data_ready(void) { CHECK(lock_depth); return ready; }
static void luna_vlan_note(unsigned dir, struct sk_buff *s) { CHECK(dir==GPON_VLAN_TX); }
static u8 luna_wan_tx_flow(const u8 *data, unsigned len, bool ctrl)
{
    CHECK(lock_depth); CHECK(len>=14 && (data[12]==0x88 || data[12]==0x81));
    for(unsigned i=0;i<maps;i++) CHECK(!mapped_active[i] || mapped_ptr[i]!=data);
    selected++; return selected_flow;
}
static dma_addr_t dma_map_single(void *dev, void *data, unsigned len, unsigned dir)
{
    CHECK(dir==DMA_TO_DEVICE && len && len<=RX_BUF_SIZE);
    CHECK(maps<32);
    unsigned i=maps++;
    if (map_fail) return 0;
    mapped_ptr[i]=data; mapped_len[i]=len; mapped_active[i]=true;
    active_maps++; return 0x10000+i*0x1000;
}
static bool dma_mapping_error(void *dev, dma_addr_t addr) { return !addr; }
static void dma_unmap_single(void *dev, dma_addr_t addr, unsigned len, unsigned dir)
{
    unsigned i=(addr-0x10000)/0x1000;
    CHECK(active_maps && i<maps && mapped_active[i] && mapped_len[i]==len && dir==DMA_TO_DEVICE);
    mapped_active[i]=false; active_maps--; unmaps++;
}
static unsigned ep_rd(struct rtl9602c_eth *e, unsigned reg) { CHECK(lock_depth); return 0; }
static void ep_wr(struct rtl9602c_eth *e, unsigned reg, u32 value) { CHECK(lock_depth); kicks++; }
static void rtl9602c_eth_tx_fetch(struct rtl9602c_eth *e) { CHECK(lock_depth); }

#ifndef HG1_TX_GENERIC
#define GPON_DATA_FLOW 1
#define GPON_CTRL_FLOW 3
#define CHECKSUM_PARTIAL 1
static bool hg1_vlan_passthrough;
#define hg1_raw_tags() hg1_vlan_passthrough
static void skb_put(struct sk_buff *s, unsigned n) { CHECK(s->len+n<=s->capacity); s->len+=n; }
#include "packet_policy_test_boundary.h"
static bool skb_vlan_tag_present(struct sk_buff *s) { return s->vlan_present; }
static struct sk_buff *__vlan_hwaccel_push_inside(struct sk_buff *s) {
    CHECK(s->vlan_present && s->len+4<=s->capacity);
    memmove(s->data+16,s->data+12,s->len-12);s->len+=4;
    s->data[12]=0x81;s->data[13]=0;s->data[14]=0x60;s->data[15]=100;
    s->vlan_present=false;return s;
}
static int skb_checksum_help(struct sk_buff *s) {s->ip_summed=0;return packet_fault==6?-EINVAL:0;}
static bool luna_gpon_ctrl_flow_ready(void) { return false; }
static bool luna_wan_control_frame(const u8 *data,unsigned n) { return false; }
#endif
#include "driver_tx.inc"

static int idle(u8 flow)
{
#ifdef HG1_TX_BEFORE
#ifdef HG1_TX_GENERIC
    luna_eth_tx_fence(&ep);
#else
    rtl9602c_eth_tx_fence(&ep);
#endif
    return 0;
#else
#ifdef HG1_TX_GENERIC
    return luna_eth_tx_idle(&ep,flow);
#else
    return rtl9602c_eth_tx_idle(&ep,flow);
#endif
#endif
}
static unsigned slot(unsigned counter)
{
#ifdef HG1_TX_GENERIC
    return tx_slot(counter);
#else
    return tx_slot(&ep,counter);
#endif
}
static void reset(void)
{
    memset(&ep,0,sizeof(ep)); memset(&lan,0,sizeof(lan)); memset(&wan,0,sizeof(wan));
    memset(ring,0,sizeof(ring)); memset(packets,0,sizeof(packets));
    memset(mapped_active,0,sizeof(mapped_active));
    memset(ep.tx_gp_flow,LUNA_TX_NO_FLOW,sizeof(ep.tx_gp_flow));
    ep.tx_ring=ring; ep.ndev=&lan; ep.c=&chip; ep.omci_sid=64;
    lan.priv=&ep; wan.priv=&ep_ptr;
    for(unsigned i=0;i<TX_RING_SIZE;i++) ep.tx_buf[i]=copy_buf[i%8];
    for(unsigned i=0;i<8;i++) {
        packets[i].data=packets[i].bytes;
        packets[i].len=packets[i].headlen=64; packets[i].capacity=RX_BUF_SIZE;
        packets[i].data[12]=0x88; packets[i].data[13]=0x64;
    }
    lock_depth=maps=unmaps=active_maps=selected=consumed=barriers=reads=kicks=0;
    ready=true; map_fail=pad_fail=linear_fail=change_at_lock=close_at_lock=terminal_at_lock=false;
    selected_flow=4;
}
static int send_wan(struct sk_buff *s)
{
#ifdef HG1_TX_GENERIC
    return luna_eth_wan_xmit(s,&wan);
#else
    return rtl9602c_eth_wan_xmit(s,&wan);
#endif
}
static int send_lan(struct sk_buff *s)
{
#ifdef HG1_TX_GENERIC
    return eth_tx_frame(&ep,&lan,s,luna_gmac_cputag_txd_pmask(1),0,true);
#else
    return rtl9602c_eth_xmit(s,&lan);
#endif
}
static void reclaim(void)
{
    lock();
#ifdef HG1_TX_GENERIC
    eth_tx_reclaim(&ep);
#else
    rtl9602c_eth_tx_reclaim(&ep);
#endif
    unlock();
}
static void completion_cases(void)
{
    /* All seven-bit flow IDs, descriptor positions and a wrapping software
     * counter. The last selected flow cannot be inferred from mutable opts3. */
    const unsigned starts[]={0,1,TX_RING_SIZE-1,UINT_MAX-1,UINT_MAX};
    for(unsigned f=0;f<128;f++) for(unsigned n=0;n<5;n++) {
        reset(); ep.tx_dirty=starts[n]; ep.tx_head=starts[n]+2;
        unsigned a=slot(starts[n]), b=slot(starts[n]+1);
        ep.tx_gp_flow[a]=(f+1)&127; ep.tx_gp_flow[b]=f;
        ring[a].opts1=ring[b].opts1=D_OWN;
        ring[b].opts3=0xdeadbeef; CHECK(idle(f)==-EAGAIN && !barriers);
        ring[b].opts1=0; CHECK(!idle(f) && barriers==1);
        CHECK(idle((f+1)&127)==-EAGAIN); CHECK(!lock_depth); scenarios++;
    }
    /* RTL9602C rotates the DMA ring on recovery; generic uses counter modulo. */
    for(unsigned i=0;i<TX_RING_SIZE;i++) {
        reset();
#ifdef HG1_TX_GENERIC
        ep.tx_head=i+1; ep.tx_dirty=i;
#else
        ep.tx_rot=i; ep.tx_head=1;
#endif
        unsigned s=slot(ep.tx_dirty); ep.tx_gp_flow[s]=0; ring[s].opts1=D_OWN;
        ep.closing=true; CHECK(idle(0)==-EAGAIN); /* closing is not completion */
        ring[s].opts1=0; CHECK(!idle(0)); scenarios++;
    }
    reset(); ep.tx_head=TX_RING_SIZE;
    for(unsigned i=0;i<TX_RING_SIZE;i++) { ep.tx_gp_flow[i]=i&127; ring[i].opts1=D_OWN; }
    CHECK(idle(127)==-EAGAIN);
    for(unsigned i=0;i<TX_RING_SIZE;i++) if(ep.tx_gp_flow[i]==127) ring[i].opts1=0;
    CHECK(!idle(127)); CHECK(idle(0)==-EAGAIN); scenarios++;
    reset(); ep.tx_head=TX_RING_SIZE+1; CHECK(idle(1)==-EIO);
    reset(); ep.tx_ring=NULL; CHECK(!idle(1)); ep.tx_head=1; CHECK(idle(1)==-ENODEV);
    reset(); CHECK(idle(128)==-EINVAL && idle(255)==-EINVAL);
#ifndef HG1_TX_GENERIC
    ep.in_recovery=true; CHECK(idle(1)==-EAGAIN); ep.in_recovery=false; CHECK(!idle(1));
#endif
    scenarios+=4;
}
static void producer_cases(void)
{
    for(unsigned f=0;f<128;f++) {
        reset(); selected_flow=f; ep.tx_dirty=ep.tx_head=UINT_MAX;
        unsigned i=slot(ep.tx_head);
        CHECK(send_wan(&packets[0])==NETDEV_TX_OK);
        CHECK(selected==1 && maps==1 && ep.tx_gp_flow[i]==f && ep.tx_head==0);
        CHECK(ring[i].opts1&D_OWN); CHECK(idle(f)==-EAGAIN);
        ring[i].opts1&=~D_OWN; CHECK(!idle(f)); reclaim();
        CHECK(!active_maps && unmaps==1 && packets[0].freed);
        CHECK(wan.stats.tx_packets==1 && !wan.stats.tx_dropped); scenarios++;
    }
    reset(); change_at_lock=true; CHECK(!send_wan(&packets[0]));
    CHECK(ep.tx_gp_flow[slot(0)]==9 && !idle(4) && idle(9)==-EAGAIN); scenarios++;
    reset(); close_at_lock=true; CHECK(!send_wan(&packets[0]));
    CHECK(!maps && !selected && !ep.tx_head && packets[0].freed); scenarios++;
    reset(); map_fail=true; CHECK(!send_wan(&packets[0]));
    CHECK(maps==1 && !active_maps && !ep.tx_head && packets[0].freed); scenarios++;
    reset(); ep.closing=true; CHECK(!send_wan(&packets[0])); CHECK(!maps && !ep.tx_head); scenarios++;
    reset(); ep.tx_ring=NULL; CHECK(!send_wan(&packets[0])); CHECK(!maps && !ep.tx_head); scenarios++;
    reset(); ep.tx_head=TX_RING_SIZE-3; ring[slot(0)].opts1=D_OWN;
    CHECK(!send_wan(&packets[0])); CHECK(!maps && packets[0].freed); scenarios++;
    reset(); packets[0].nonlinear=true; packets[0].headlen=8;
    CHECK(!send_wan(&packets[0])); CHECK(selected==1 && maps==1 && idle(4)==-EAGAIN); scenarios++;
#ifndef HG1_TX_GENERIC
    reset(); linear_fail=true; CHECK(!send_wan(&packets[0]));
    CHECK(!maps && !ep.tx_head && packets[0].freed); scenarios++;
    reset(); pad_fail=true; CHECK(!send_wan(&packets[0])); CHECK(!maps && !ep.tx_head); scenarios++;
    for(unsigned closed=0;closed<2;closed++) {
        reset();
        if(closed) ep.closing=true; else ep.tx_ring=NULL;
        CHECK(send_lan(&packets[0])==NETDEV_TX_OK);
        CHECK(!maps && !kicks && !ep.tx_head && packets[0].freed && consumed==1);
        CHECK(lan.stats.tx_dropped==1 && !lan.stats.tx_packets); scenarios++;
    }
#endif
#ifndef HG1_TX_GENERIC
    /* Terminal closure is independent of the reversible recovery gate, and
     * can win at the publication lock after the packet was prepared. */
    for (unsigned late=0;late<2;late++) for (unsigned wan_path=0;wan_path<2;wan_path++) {
        reset();
        if (late) terminal_at_lock=true; else ep.terminal=true;
        CHECK((wan_path?send_wan(&packets[0]):send_lan(&packets[0]))==NETDEV_TX_OK);
        CHECK(!ep.closing && ep.terminal && !maps && !kicks && !ep.tx_head);
        CHECK(packets[0].freed && !active_maps);scenarios++;
    }
#endif
    /* A WAN descriptor's old owner must not survive reuse for LAN or OMCI. */
    reset(); unsigned i=slot(0); ep.tx_gp_flow[i]=4;
    CHECK(!send_lan(&packets[0])); CHECK(ep.tx_gp_flow[i]==LUNA_TX_NO_FLOW && !idle(4)); scenarios++;
    reset(); i=slot(0); ep.tx_gp_flow[i]=4;
#ifdef HG1_TX_GENERIC
    CHECK(!luna_eth_omci_xmit(&ep,packets[0].data,48));
#else
    lock();
    dma_addr_t da=dma_map_single(NULL,packets[0].data,48,DMA_TO_DEVICE);
    CHECK(txd_take_slot(&ep,&packets[0],da,48)==i);
    ring[i].opts3=rtl9602c_omci_txd_word3(0,64);
    txd_publish(&ep,i,txd_word0_steered(48),false); unlock();
#endif
    CHECK(ep.tx_gp_flow[i]==LUNA_TX_NO_FLOW && !idle(4)); scenarios++;
    reset(); packets[0].len=42; CHECK(!send_wan(&packets[0]));
    CHECK(ep.tx_buf_len[slot(0)]==60 && ep.tx_gp_flow[slot(0)]==4); scenarios++;
    /* Completion is per flow even with LAN and other WAN traffic in flight. */
    reset(); CHECK(!send_wan(&packets[0])); CHECK(!send_lan(&packets[1]));
    selected_flow=9; CHECK(!send_wan(&packets[2]));
    CHECK(active_maps==3 && idle(4)==-EAGAIN && idle(9)==-EAGAIN);
    ring[slot(0)].opts1&=~D_OWN; CHECK(!idle(4) && idle(9)==-EAGAIN);
    reclaim(); CHECK(active_maps==2 && ep.tx_dirty==1);
    ring[slot(2)].opts1&=~D_OWN; CHECK(!idle(9));
    ring[slot(1)].opts1&=~D_OWN; reclaim();
    CHECK(!active_maps && ep.tx_dirty==ep.tx_head && unmaps==3); scenarios++;
}
static void result(unsigned n, const char *label)
{
    char s[80], digits[16]; unsigned i=0, j=0;
    while(label[j]) { s[j]=label[j]; j++; }
    do { digits[i++]='0'+n%10; n/=10; } while(n);
    while(i) s[j++]=digits[--i];
    s[j]=0; puts(s);
}
#ifndef HG1_TX_GENERIC
static void policy_producer_cases(void)
{
    for(unsigned u=0;u<2;u++) for(unsigned insert=0;insert<2;insert++)
        for(unsigned fault=0;fault<=6;fault++) {
            reset();ep.rx_binding_required=true;hg1_vlan_passthrough=false;
            packet_policy_init(u?329:11,700,42,insert);
            packet_policy_frame(packets[0].data,!insert,100);
            u8 original[64];memcpy(original,packets[0].data,64);
            packet_fault=fault;
            if(fault==1)omci_runtime_withdraw(&packet_runtime);
            if(fault==2)packet_runtime.installed[0]=2;
            if(fault==5)packets[0].capacity=packets[0].len;
            if(fault==6)packets[0].ip_summed=CHECKSUM_PARTIAL;
            CHECK(send_wan(&packets[0])==NETDEV_TX_OK);
            bool pass=!fault || (fault==5 && !insert);
            CHECK(maps==(unsigned)pass && !selected);
            CHECK(wan.stats.tx_packets==(unsigned)pass && wan.stats.tx_dropped==(unsigned)!pass);
            if(pass) {
                CHECK(ep.tx_gp_flow[slot(0)]==42 && idle(42)==-EAGAIN);
                CHECK(packets[0].len==64+4*insert);
                CHECK(!memcmp(packets[0].data,original,12));
                CHECK(packets[0].data[12]==0x81 && packets[0].data[13]==0);
                CHECK(packets[0].data[14]==0x61 && packets[0].data[15]==0xf4);
                CHECK(!memcmp(packets[0].data+16,original+(insert?12:16),insert?52:48));
                ring[slot(0)].opts1&=~D_OWN;reclaim();CHECK(!active_maps);
            } else CHECK(packets[0].freed && !ep.tx_head && !active_maps);
            scenarios++;
        }
    reset();ep.rx_binding_required=true;hg1_vlan_passthrough=false;
    packet_policy_init(329,0,0,false);packet_policy_frame(packets[0].data,false,0);
    packets[0].vlan_present=true;
    CHECK(!send_wan(&packets[0]) && maps==1 && !packets[0].vlan_present);
    CHECK(ep.tx_gp_flow[slot(0)]==0 && packets[0].len==68);
    CHECK(packets[0].data[14]==0x61 && packets[0].data[15]==0xf4);scenarios++;
    reset();ep.rx_binding_required=true;hg1_vlan_passthrough=true;
    packet_policy_frame(packets[0].data,true,100);u8 original[64];memcpy(original,packets[0].data,64);
    omci_runtime_withdraw(&packet_runtime);
    CHECK(!send_wan(&packets[0]) && maps==1 && selected==1);
    CHECK(!memcmp(original,packets[0].data,64));scenarios++;
    reset();ep.rx_binding_required=true;hg1_vlan_passthrough=true;
    packet_policy_wire_init(700,42);
    packet_policy_frame(packets[0].data,true,500);
    memcpy(original,packets[0].data,64);
    CHECK(!send_wan(&packets[0]) && maps==1 && !selected && !packet_writes);
    CHECK(ep.tx_gp_flow[slot(0)]==42 && !memcmp(original,packets[0].data,64));
    ring[slot(0)].opts1&=~D_OWN;reclaim();CHECK(!active_maps);scenarios++;
    memset(&packet_runtime,0,sizeof(packet_runtime));
}
#endif
int main(void)
{
    completion_cases(); producer_cases();
#ifndef HG1_TX_GENERIC
    policy_producer_cases();
#endif
    result(assertions,"TX lifetime assertions: "); result(scenarios,"TX lifetime scenarios: ");
    return 0;
}
