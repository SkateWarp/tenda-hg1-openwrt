/* SPDX-License-Identifier: GPL-2.0-only */
/* The actual driver's RX loop, real OMCI parser and independent packet bytes.
 * Synthetic DMA and skb boundaries do not model a running Realtek engine. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#ifdef HG1_RX_THREADS
#include <pthread.h>
typedef pthread_mutex_t spinlock_t;
#else
typedef bool spinlock_t;
#endif
#include "gpon_omci_me.h"
#include "luna_gmac_logic.h"
#include "rtl9602c_l34_logic.h"

#define BIT(n) (1u << (n))
#define D_OWN BIT(31)
#define D_EOR BIT(30)
#define D_FS BIT(29)
#define D_LS BIT(28)
#define RXD_CRCERR BIT(27)
#define RXD_RCDF BIT(24)
#define RXD_LEN_MASK 0x1fff
#define RX_BUF_SIZE 2048
#define DMA_BUS_WINDOW 0x20000000u
#define DMA_FROM_DEVICE 0
#define GPON_VLAN_RX 0
#define pr_info(...) ((void)0)
#define RING 4
typedef unsigned long dma_addr_t;

struct net_device {
    struct { unsigned rx_dropped, rx_length_errors, rx_errors, rx_packets, rx_bytes; } stats;
    u8 dev_addr[6];
    bool running;
};
struct sk_buff { u8 *data; unsigned len, protocol, capacity; struct net_device *dev; };
struct napi_struct { int unused; };
struct rx_desc { u32 opts1, addr, opts2, opts3; };
struct rtl9602c_rxq {
    struct rx_desc *ring;
    struct sk_buff **skb;
    dma_addr_t *buf_dma;
    u8 *retired;
    unsigned head, n;
};
struct luna_sw_map { const struct luna_rx_layout *rx_layout; unsigned pon_port, omci_cpu_reason; };
struct rtl9602c_eth {
    struct net_device *ndev, *wan_ndev;
    void *dev;
    const struct luna_sw_map *swm;
    struct napi_struct napi;
    bool omci_trap_on, rx_binding_required;
    struct rtl9602c_rxq rxq[2];
    unsigned n_rxq;
    spinlock_t rx_retire_lock;
    unsigned host_port;
    u32 dbg_filled, dbg_err, dbg_good, dbg_omci_rx, dbg_omci_rxlen, dbg_rxlen;
    u8 dbg_omci_rxbuf[48], dbg_rxbuf[48];
    u32 dbg_rx_opts2, dbg_rx_opts3, dbg_rx_control_closed, dbg_rx_unknown_source;
    u32 dbg_rx_binding_unavailable, dbg_rx_binding_revoked;
    u32 dbg_rx_retired;
};
static struct {
    struct sk_buff skb;
    u8 bytes[RX_BUF_SIZE];
    bool live;
} pool[12];
static struct net_device lan, wan;
static struct rtl9602c_eth ep;
static struct rtl9602c_eth *const test_ep=&ep;
static struct rx_desc descriptors[RING];
static struct sk_buff *buffers[RING];
static dma_addr_t mappings[RING];
static u8 retired_flags[RING];
static struct rx_desc control_descriptors[RING];
static struct sk_buff *control_buffers[RING];
static dma_addr_t control_mappings[RING];
static u8 control_retired[RING];
#define dataq (ep.rxq[0])
static const struct luna_sw_map map = {&luna_rx_layout_rtl9602c, 2, 246};
static struct omci_onu onu;
static unsigned alloc_fail, unmaps, rearms, barriers, consumed, omci_frames, replies;
static unsigned notes, untags, lan_frames, wan_frames, checks, scenarios;
static bool barrier_pending, metadata_after_barrier, invalidate_after_unmap;
static bool hg1_vlan_passthrough = true;
#define hg1_raw_tags() hg1_vlan_passthrough
static bool data_admitted = true;
static bool luna_gpon_data_ready(void) { return data_admitted; }
static bool receive_only_admitted;
static bool luna_gpon_receive_ready(void) { return data_admitted || receive_only_admitted; }
#include "rx_binding_test_boundary.h"
static unsigned binding_change;
static unsigned magic = 0xabc123; /* ordinary .data for QEMU 4.2 ELF loading */
static u32 publish_opts2, publish_opts3;
static u8 delivered[RX_BUF_SIZE], omci_delivered[OMCI_LEN];
static unsigned delivered_len, omci_len;
#define CHECK(x) do { checks++; assert(x); } while (0)
static unsigned rx_lock_depth;
#ifdef HG1_RX_RETIRE
static void rtl9602c_eth_rx_retire_completed(void *cookie, u8 flow);
#endif

/* The binding publisher keeps its own real host mutex. NIC leaf locking
 * additionally checks that no allocation, stack or OMCI call occurs inside. */
#undef spin_lock_irqsave
#undef spin_unlock_irqrestore
#ifdef HG1_RX_THREADS
#define spin_lock_irqsave(lock, flags) do { \
    (flags)=0; CHECK((lock)==&test_ep->rx_retire_lock && !rx_lock_depth); \
    CHECK(!pthread_mutex_lock(lock)); rx_lock_depth++; \
} while (0)
#define spin_unlock_irqrestore(lock, flags) do { \
    (void)(flags); CHECK((lock)==&test_ep->rx_retire_lock && rx_lock_depth==1); \
    rx_lock_depth--; CHECK(!pthread_mutex_unlock(lock)); \
} while (0)
#else
#define spin_lock_irqsave(lock, flags) do { \
    (flags)=0; CHECK((lock)==&test_ep->rx_retire_lock && !rx_lock_depth && !*(lock)); \
    *(lock)=true; rx_lock_depth++; \
} while (0)
#define spin_unlock_irqrestore(lock, flags) do { \
    (void)(flags); CHECK((lock)==&test_ep->rx_retire_lock && rx_lock_depth==1 && *(lock)); \
    *(lock)=false; rx_lock_depth--; \
} while (0)
#endif

static u64 read_once(const void *ptr, unsigned size)
{
    for(unsigned k=0;k<ep.n_rxq;k++) for(unsigned i=0;i<ep.rxq[k].n;i++) {
        struct rx_desc *d=&ep.rxq[k].ring[i];
        if (ptr == &d->opts1) {
#ifdef HG1_RX_RETIRE
            CHECK(rx_lock_depth==1);
#endif
            barrier_pending = true;
            if (binding_change == 7) luna_rx_binding_set(85,3000,true);
        }
        if (ptr == &d->opts2 || ptr == &d->opts3) CHECK(!barrier_pending);
    }
    if (size == 1) return *(const u8 *)ptr;
    CHECK(size == 4);
    return *(const u32 *)ptr;
}
#define READ_ONCE(x) ((__typeof__(x))read_once(&(x), sizeof(x)))
static void dma_rmb(void)
{
    CHECK(barrier_pending);
    barriers++;
    barrier_pending = false;
    if (binding_change == 6) luna_rx_binding_set(85,3000,true);
    if (binding_change == 8) luna_rx_binding_set(7,0,false);
    if (metadata_after_barrier) {
        descriptors[dataq.head].opts2 = publish_opts2;
        descriptors[dataq.head].opts3 = publish_opts3;
    }
}
static struct sk_buff *allocate(void)
{
    for (unsigned i = 0; i < 12; i++) if (!pool[i].live) {
        pool[i].live = true;
        pool[i].skb = (struct sk_buff){.data=pool[i].bytes,.capacity=RX_BUF_SIZE};
        memset(pool[i].bytes, 0xa5, RX_BUF_SIZE);
        return &pool[i].skb;
    }
    assert(!"test skb pool exhausted"); return NULL;
}
static void dev_kfree_skb_any(struct sk_buff *skb)
{
    for (unsigned i = 0; i < 12; i++) if (&pool[i].skb == skb) {
        CHECK(pool[i].live); pool[i].live=false; consumed++; return;
    }
    assert(!"foreign skb");
}
static struct sk_buff *luna_rx_alloc(struct net_device *n, void *d, unsigned len, dma_addr_t *dma)
{
    CHECK(!rx_lock_depth);
    CHECK(len == RX_BUF_SIZE);
    if (alloc_fail) return NULL;
    if (binding_change == 1) luna_rx_binding_set(85, 0, false);
    if (binding_change == 2) luna_rx_binding_set(85, 3000, true);
    if (binding_change == 5) luna_rx_binding_set(7, 0, false);
#ifdef HG1_RX_RETIRE
    if (binding_change == 9) {
        luna_rx_binding_set(85,0,false);
        rtl9602c_eth_rx_retire_completed(&ep,85);
        luna_rx_binding_set(85,3000,true);
    }
#endif
    *dma = magic; return allocate();
}
static void dma_unmap_single(void *d, dma_addr_t address, unsigned len, unsigned direction)
{
    CHECK(!rx_lock_depth);
    CHECK(len == RX_BUF_SIZE && address == magic && direction == DMA_FROM_DEVICE);
    unmaps++;
    if (binding_change == 3) {
        luna_rx_binding_set(85, 0, false);
        luna_rx_binding_set(85, 2085, true); /* Same GEM, new association. */
    }
    if (binding_change == 4) luna_rx_binding_set(85, 3000, true);
    if (invalidate_after_unmap) {
        descriptors[dataq.head].opts2 = 0;
        descriptors[dataq.head].opts3 = 0;
    }
}
static bool publish_barrier;
static void dma_wmb(void)
{
#ifdef HG1_RX_RETIRE
    CHECK(rx_lock_depth==1);
#endif
    CHECK(!publish_barrier);publish_barrier=true;
}
static void descriptor_publish(u32 *target,u32 value)
{
    CHECK(publish_barrier);publish_barrier=false;
    bool found=false;
    for(unsigned k=0;k<ep.n_rxq;k++) for(unsigned i=0;i<ep.rxq[k].n;i++) {
        struct rtl9602c_rxq *q=&ep.rxq[k];struct rx_desc *d=&q->ring[i];
        if(target!=&d->opts1)continue;
        CHECK(!found && !d->opts2 && !d->opts3);
#ifdef HG1_RX_RETIRE
        CHECK(rx_lock_depth==1 && !q->retired[i]);
#endif
        CHECK(value==(D_OWN|RX_BUF_SIZE|(i==q->n-1?D_EOR:0)));
        found=true;
    }
    CHECK(found);*target=value;rearms++;
}
#define WRITE_ONCE(x,value) descriptor_publish(&(x),(value))
#include "rx_publish.inc"
static void skb_put(struct sk_buff *s, unsigned n)
{ CHECK(s->len+n <= s->capacity); s->len+=n; }
static void skb_pull(struct sk_buff *s, unsigned n)
{ CHECK(n <= s->len); s->len-=n; s->data+=n; s->capacity-=n; }
#define ETH_RX_GEOM_SKB
#include "eth_rx_geom.h"
static const struct eth_rx_layout rtl9602c_rx_layout = {
    .prefix=2, .fcs=ETH_RX_FCS_IN_LEN, .buf=RX_BUF_SIZE,
};
static bool netif_running(const struct net_device *d) { return d->running; }
static unsigned eth_type_trans(struct sk_buff *s, struct net_device *d)
{ CHECK(s->len >= 14); s->dev=d; return (unsigned)s->data[12]<<8 | s->data[13]; }
static void received(struct sk_buff *s)
{
    CHECK(!rx_lock_depth);
    CHECK(!publish_barrier);
    CHECK(s->dev==&lan || s->dev==&wan);
    if (s->dev==&lan) lan_frames++; else wan_frames++;
    delivered_len=s->len; memcpy(delivered,s->data,s->len); dev_kfree_skb_any(s);
}
static void netif_rx(struct sk_buff *s) { received(s); }
static void napi_gro_receive(struct napi_struct *n, struct sk_buff *s) { received(s); }
static void luna_vlan_note(int dir, struct sk_buff *s) { CHECK(dir==GPON_VLAN_RX); notes++; }
static void luna_mcast_untag(struct sk_buff *s, struct net_device *n) { CHECK(n==&wan); untags++; }
static void luna_rx_len_note(const u8 *data, unsigned len, bool wan) {}
static void rtl9602c_eth_omci_input(struct rtl9602c_eth *e, const u8 *data, unsigned len)
{
    CHECK(!rx_lock_depth);
    u8 response[OMCI_LEN];
    struct omci_accepted accepted;
    omci_frames++; omci_len=len;
    memcpy(omci_delivered,data,min_t(unsigned,len,OMCI_LEN));
    if (omci_onu_input_ex(&onu,data,len,response,&accepted)) {
        CHECK(omci_mic_ok(response,OMCI_LEN)); replies++;
    }
}
#include "packet_policy_test_boundary.h"
#include "driver_rx.inc"

static void reset(void)
{
#ifdef HG1_RX_THREADS
    static bool initialized;
    if (initialized) CHECK(!pthread_mutex_destroy(&ep.rx_retire_lock));
#endif
    memset(pool,0,sizeof(pool)); memset(&lan,0,sizeof(lan)); memset(&wan,0,sizeof(wan));
    memset(&ep,0,sizeof(ep)); memset(descriptors,0,sizeof(descriptors));
    memset(retired_flags,0,sizeof(retired_flags));
    memset(control_retired,0,sizeof(control_retired));
    memset(control_descriptors,0,sizeof(control_descriptors));
    CHECK(!rx_lock_depth);
#ifdef HG1_RX_THREADS
    CHECK(!pthread_mutex_init(&ep.rx_retire_lock,NULL)); initialized=true;
#endif
    dataq=(struct rtl9602c_rxq){descriptors,buffers,mappings,retired_flags,0,RING};
    ep.n_rxq=1;
    lan.running=wan.running=true;
    memcpy(wan.dev_addr,(u8[]){0x02,0x12,0x34,0x0a,0x56,0x78},6);
    ep.ndev=&lan; ep.wan_ndev=&wan; ep.swm=&map; ep.host_port=0xff; ep.omci_trap_on=true;
    ep.rx_binding_required=true;
    rx_binding_reset(); binding_change=0;
    for(unsigned i=0;i<LUNA_RX_BINDING_FLOWS;i++) luna_rx_binding_set(i,2000+i,true);
    dataq.head=0;
    for(unsigned i=0;i<RING;i++) { buffers[i]=allocate(); mappings[i]=magic; descriptors[i].opts1=D_OWN; }
    alloc_fail=unmaps=rearms=barriers=consumed=omci_frames=replies=0;
    notes=untags=lan_frames=wan_frames=delivered_len=omci_len=0;
    metadata_after_barrier=invalidate_after_unmap=barrier_pending=false;
    hg1_vlan_passthrough=true;
    data_admitted=true;
    receive_only_admitted=false;
    omci_onu_init(&onu,(const u8 *)"TEST0000",0);
    scenarios++;
}
static void packet_on(struct rtl9602c_rxq *q, const u8 *data, unsigned n,
                      u32 flags, unsigned source, unsigned reason, unsigned stream)
{
    struct rx_desc *d=&q->ring[q->head];
    CHECK(n+6 <= RX_BUF_SIZE);
    memcpy(q->skb[q->head]->data+2,data,n);
    memset(q->skb[q->head]->data+2+n,0x91,4); /* independent Ethernet FCS bytes */
    d->opts1=D_FS|D_LS|flags|(n+4);
    d->opts2=0x80010000u|(stream<<20)|0xabc;
    d->opts3=(source<<28)|(reason<<13);
}
static void packet(const u8 *data, unsigned n, u32 flags, unsigned source, unsigned reason, unsigned stream)
{ packet_on(&dataq,data,n,flags,source,reason,stream); }
static void drain(bool napi)
{
    unsigned head=dataq.head;
    CHECK(rtl9602c_eth_rx(&ep,&dataq,1,napi)==1);
    CHECK(dataq.head==(head+1)%RING && (descriptors[head].opts1&D_OWN));
    CHECK(rearms==1 && (alloc_fail?unmaps==0:unmaps==1));
}
static void ethernet(u8 *p)
{
    memset(p,0,96);
    memcpy(p,wan.dev_addr,6);
    memcpy(p+6,(u8[]){2,0,0,0,0,1},6);
    /* QinQ with independently selected TPID, priority, DEI and inner VID. */
    memcpy(p+12,(u8[]){0x88,0xa8,0xb1,0xf4,0x81,0,0x72,0x58,0x88,0x64},10);
    for(unsigned i=22;i<96;i++)p[i]=(u8)(i*17);
}
static void omci_create(u8 *p)
{
    memset(p,0,OMCI_LEN);
    memcpy(p,(u8[]){1,2,0x44,0x0a,0,171,0,77,10,6,1},11);
    omci_finalize(p);
}

static void packet_paths(void)
{
    u8 frame[96], req[OMCI_LEN];
    /* A valid OMCI Create carried by LAN must never reach the MIB owner. */
    reset(); omci_create(req);
    packet(req,48,0,0,0,0); drain(true);
    CHECK(lan_frames==1 && !wan_frames && !omci_frames && !onu.store_n);
    reset(); ethernet(frame);
    /* This destination MAC also has the inherited payload OMCI signature. */
    packet(frame,sizeof(frame),0,0,0,0); drain(true);
    CHECK(lan_frames==1 && !wan_frames && !omci_frames && !onu.store_n);
    CHECK(ep.host_port==0 && delivered_len==96 && !memcmp(delivered,frame,96));
    reset(); ethernet(frame); frame[3]=0x55; memcpy(wan.dev_addr,frame,6);
    packet(frame,96,0,1,0,4); drain(false);
    CHECK(lan_frames==1 && !wan_frames && !omci_frames && ep.host_port==1);
    for(unsigned src=0;src<16;src++)for(unsigned marked=0;marked<4;marked++) {
        reset(); omci_create(req);
        packet(req,48,marked&1?0x4000:0,src,marked&2?246:0,65);
        drain(true);
        bool control=marked!=0;
        CHECK(omci_frames==(unsigned)(src==2 && control));
        CHECK(onu.store_n==(unsigned)(src==2 && control));
        CHECK(lan_frames==(unsigned)(src<2 && !control));
        CHECK(wan_frames==(unsigned)(src==2 && !control));
        if(control && src==2) CHECK(replies==1 && omci_len==48 && !memcmp(omci_delivered,req,48));
        if(src>2 || control)CHECK(ep.host_port==0xff);
    }
    reset(); ethernet(frame); packet(frame,96,0,2,0,85); drain(true);
    CHECK(wan_frames==1 && !lan_frames && notes==1 && !untags && ep.host_port==0xff);
    CHECK(delivered_len==96 && !memcmp(delivered,frame,96));
    reset(); ethernet(frame); hg1_vlan_passthrough=false; ep.rx_binding_required=false;
    packet(frame,96,0,2,0,5); drain(true); CHECK(untags==1);
    for(unsigned i=0;i<2;i++) {
        reset(); ethernet(frame);
        if(i)wan.running=false;else ep.wan_ndev=NULL;
        packet(frame,96,0,2,0,1);drain(false);
        CHECK(!wan_frames && !lan_frames && !omci_frames && ep.host_port==0xff);
        CHECK(i?wan.stats.rx_dropped==1:lan.stats.rx_dropped==1);
    }
    reset(); omci_create(req); ep.omci_trap_on=false;
    packet(req,48,0x4000,2,246,64);drain(true);
    CHECK(!omci_frames && !wan_frames && !lan_frames && !onu.store_n);
    for(unsigned error=0;error<2;error++) {
        reset();omci_create(req);packet(req,48,error?RXD_RCDF:RXD_CRCERR,2,246,64);drain(true);
        CHECK(!omci_frames && !wan_frames && !lan_frames && lan.stats.rx_errors==1 && !onu.store_n);
    }
    reset();omci_create(req);req[44]^=1;
    packet(req,48,0x4000,2,246,64);drain(true);
    CHECK(omci_frames==1 && !replies && !onu.store_n && onu.rx_bad_mic==1);
    reset();omci_create(req);packet(req,44,0x4000,2,246,64);drain(true);
    CHECK(omci_frames==1 && !replies && !onu.store_n && onu.rx_runt==1);
}

static void descriptor_lifetime(void)
{
    u8 frame[96],req[OMCI_LEN];
    reset();ethernet(frame);packet(frame,96,0,0,0,0);alloc_fail=1;drain(true);
    CHECK(!consumed && !omci_frames && !wan_frames && !lan_frames && lan.stats.rx_dropped==1);
    reset();CHECK(!rtl9602c_eth_rx(&ep,&dataq,4,true));
    CHECK(!barriers && !rearms && !consumed && !unmaps);
    reset();ethernet(frame);packet(frame,96,0,2,0,85);
    publish_opts2=descriptors[0].opts2;publish_opts3=descriptors[0].opts3;
    descriptors[0].opts2=0;descriptors[0].opts3=0;
    metadata_after_barrier=invalidate_after_unmap=true;drain(true);
    CHECK(wan_frames==1 && !lan_frames && barriers==1);
    CHECK(ep.dbg_rx_opts2==publish_opts2 && ep.dbg_rx_opts3==publish_opts3);
    reset();omci_create(req);packet(req,48,0x4000,2,0,64);
    invalidate_after_unmap=true;drain(false);CHECK(omci_frames==1 && replies==1);
    for(unsigned flags=0;flags<4;flags++) {
        reset();ethernet(frame);packet(frame,96,0,0,0,0);
        descriptors[0].opts1&=~(D_FS|D_LS);
        if(flags&1)descriptors[0].opts1|=D_FS;
        if(flags&2)descriptors[0].opts1|=D_LS;
        drain(true);CHECK(lan_frames==(unsigned)(flags==3));
    }
    /* Independent byte counts, all low 14-bit lengths, without filling beyond DMA. */
    for(unsigned len=0;len<0x4000;len++) {
        reset();ethernet(frame);packet(frame,96,0,0,0,0);
        descriptors[0].opts1=D_FS|D_LS|len;
        drain(false);
        bool valid=len>=18 && len<=RX_BUF_SIZE-2;
        CHECK(lan_frames==(unsigned)valid && !wan_frames && !omci_frames);
        if(valid)CHECK(delivered_len==len-4);
    }
    reset();ethernet(frame);
    for(unsigned i=0;i<97;i++) {
        unsigned old_consumed=consumed;
        packet(frame,96,0,i%2,0,0);rearms=unmaps=0;drain(i%2);
        CHECK(consumed==old_consumed+1);
    }
    CHECK(lan_frames==97);
}

#ifdef HG1_RX_RETIRE
static void control_ring(void)
{
    ep.rxq[1]=(struct rtl9602c_rxq){control_descriptors,control_buffers,
                                 control_mappings,control_retired,0,RING};
    ep.n_rxq=2;
    for(unsigned i=0;i<RING;i++) {
        control_buffers[i]=allocate(); control_mappings[i]=magic;
        control_descriptors[i].opts1=D_OWN;
    }
}
static void retire_identity(unsigned flow)
{
    luna_rx_binding_set(flow,0,false);
    rtl9602c_eth_rx_retire_completed(&ep,flow);
    luna_rx_binding_set(flow,3000,true);
}
static void completed_retirement(void)
{
    u8 frame[96],request[OMCI_LEN];

    /* Every SID, either physical RX ring, every slot, both RX callers.
     * The binding is already replaced before RX first observes OWN. */
    for(unsigned napi=0;napi<2;napi++) for(unsigned flow=0;flow<128;flow++)
    for(unsigned k=0;k<2;k++) for(unsigned slot=0;slot<RING;slot++) {
        reset(); control_ring(); ethernet(frame);
        struct rtl9602c_rxq *q=&ep.rxq[k]; q->head=slot;
        packet_on(q,frame,96,0,2,0,flow);
        retire_identity(flow);
        CHECK(q->retired[slot] && !rx_lock_depth);
        CHECK(rtl9602c_eth_rx(&ep,q,1,napi)==1);
        CHECK(!q->retired[slot] && (q->ring[slot].opts1&D_OWN));
        CHECK(ep.dbg_rx_retired==1 && !wan_frames && !lan_frames && !omci_frames);
        CHECK(!notes && !untags && !ep.dbg_rx_binding_unavailable && !ep.dbg_rx_binding_revoked);
        /* A reused slot must accept a fresh frame for the new binding. */
        q->head=slot; packet_on(q,frame,96,0,2,0,flow);
        CHECK(rtl9602c_eth_rx(&ep,q,1,napi)==1 && wan_frames==1);
        CHECK(!q->retired[slot] && ep.dbg_rx_retired==1);
    }
    /* A full CPU-owned ring needs no ring-empty observation or future frame
     * to preserve marks, including a repeated retirement for another SID. */
    reset();control_ring();ethernet(frame);
    for(unsigned k=0;k<2;k++) for(unsigned slot=0;slot<RING;slot++) {
        ep.rxq[k].head=slot;packet_on(&ep.rxq[k],frame,96,0,2,0,85);
    }
    retire_identity(85);rtl9602c_eth_rx_retire_completed(&ep,86);
    for(unsigned k=0;k<2;k++) {
        ep.rxq[k].head=0;
        for(unsigned slot=0;slot<RING;slot++)CHECK(ep.rxq[k].retired[slot]);
        CHECK(rtl9602c_eth_rx(&ep,&ep.rxq[k],RING,true)==RING);
    }
    CHECK(ep.dbg_rx_retired==2*RING && !wan_frames);

    /* Unrelated LAN, OMCI and another data SID retain their own handling. */
    for(unsigned kind=0;kind<4;kind++) for(unsigned k=0;k<2;k++) {
        reset();control_ring();ethernet(frame);omci_create(request);
        struct rtl9602c_rxq *q=&ep.rxq[k];
        if(kind==0)packet_on(q,frame,96,0,0,0,85);
        if(kind==1)packet_on(q,request,48,0x4000,2,246,64);
        if(kind==2)packet_on(q,frame,96,0,2,0,86);
        if(kind==3)packet_on(q,frame,96,0,2,0,85),q->ring[0].opts1|=D_OWN;
        retire_identity(85);CHECK(!q->retired[0]);
        CHECK(rtl9602c_eth_rx(&ep,q,1,true)==(kind!=3));
        CHECK(lan_frames==(kind==0) && omci_frames==(kind==1) && wan_frames==(kind==2));
    }
    /* No buffers can be dereferenced by the callback after delivery/free. */
    reset();ethernet(frame);packet(frame,96,0,2,0,85);binding_change=9;
    drain(true);CHECK(ep.dbg_rx_binding_revoked==1 && !wan_frames && !retired_flags[0]);
    binding_change=0;packet(frame,96,0,2,0,85);rearms=unmaps=0;drain(true);
    CHECK(wan_frames==1);

    /* Allocation failure consumes the old descriptor without replacing its
     * buffer and clears the mark before returning OWN to the engine. */
    reset();ethernet(frame);packet(frame,96,0,2,0,85);retire_identity(85);alloc_fail=1;
    drain(false);CHECK(!retired_flags[0] && !unmaps && !consumed && !wan_frames);
    alloc_fail=0;dataq.head=0;packet(frame,96,0,2,0,85);rearms=unmaps=0;drain(false);
    CHECK(wan_frames==1);
    reset();ep.n_rxq=2;ep.rxq[0].ring=ep.rxq[1].ring=NULL;
    rtl9602c_eth_rx_retire_completed(&ep,85);CHECK(!rx_lock_depth);
}
#endif

static void binding_paths(void)
{
    u8 frame[96], req[OMCI_LEN];
    struct luna_rx_binding binding, saved;

    for (unsigned napi=0;napi<2;napi++) for (unsigned flow=0;flow<128;flow++) {
        reset(); ethernet(frame);
        luna_rx_binding_set(flow, 0, false);
        packet(frame,96,0,2,0,flow); drain(napi);
        CHECK(!wan_frames && !lan_frames && !omci_frames && !notes && !untags);
        CHECK(ep.dbg_rx_binding_unavailable==1 && !ep.dbg_rx_binding_revoked && wan.stats.rx_dropped==1);
        /* Zero is an ordinary GEM identity, including internal flow zero. */
        luna_rx_binding_set(flow, 0, true); rearms=unmaps=0;
        packet(frame,96,0,2,0,flow); drain(napi);
        CHECK(wan_frames==1 && delivered_len==96 && !memcmp(delivered,frame,96));
        CHECK(rx_snapshot_now(flow,&binding) && binding.gem==0 && binding.flow==flow);
    }
    for (unsigned napi=0;napi<2;napi++) for (unsigned change=1;change<=5;change++) {
        reset(); ethernet(frame); binding_change=change;
        packet(frame,96,0,2,0,85); drain(napi);
        CHECK(wan_frames==(unsigned)(change==5) && !lan_frames && !omci_frames);
        CHECK(ep.dbg_rx_binding_revoked==(unsigned)(change!=5) && !ep.dbg_rx_binding_unavailable);
        binding_change=0; luna_rx_binding_set(85,4095,true); rearms=unmaps=0;
        packet(frame,96,0,2,0,85); drain(napi);
        CHECK(wan_frames==1+(unsigned)(change==5));
    }
    for (unsigned napi=0;napi<2;napi++) for (unsigned change=6;change<=8;change++) {
        reset(); ethernet(frame); binding_change=change;
        packet(frame,96,0,2,0,85); drain(napi);
        CHECK(wan_frames==(unsigned)(change==8) && !lan_frames && !omci_frames);
        CHECK(ep.dbg_rx_binding_unavailable==(unsigned)(change!=8) && !ep.dbg_rx_binding_revoked);
    }
    reset(); ethernet(frame); ep.rx_binding_required=false;
    luna_rx_binding_set(85,0,false);
    packet(frame,96,0,2,0,85); drain(true);
    CHECK(wan_frames==1 && !ep.dbg_rx_binding_unavailable && !ep.dbg_rx_binding_revoked);
    reset(); rx_binding_reset(); data_admitted=false; omci_create(req);
    packet(req,48,0x4000,2,246,64); drain(true);
    CHECK(omci_frames==1 && replies==1 && !wan_frames);
    reset(); rx_binding_reset(); data_admitted=false; ethernet(frame);
    packet(frame,96,0,0,0,0); drain(true); CHECK(lan_frames==1 && !wan_frames);

    reset(); memset(&binding,0xa5,sizeof(binding)); memcpy(&saved,&binding,sizeof(binding));
    CHECK(!rx_snapshot_now(128,&binding) && !memcmp(&binding,&saved,sizeof(binding)));
    CHECK(!rx_snapshot_now(~0u,&binding) && !memcmp(&binding,&saved,sizeof(binding)));
    CHECK(!luna_gpon_rx_snapshot(85,~(u64)0,&binding) && !memcmp(&binding,&saved,sizeof(binding)));
    CHECK(!rx_snapshot_now(1,NULL) && !luna_gpon_rx_validate(NULL));
    CHECK(!luna_gpon_rx_validate(&binding));
    CHECK(rx_snapshot_now(85,&binding)); saved=binding;
    binding.gem++; CHECK(!luna_gpon_rx_validate(&binding));
    binding=saved; binding.version++; CHECK(!luna_gpon_rx_validate(&binding));
    binding=saved; binding.flow=128; CHECK(!luna_gpon_rx_validate(&binding));
    CHECK(luna_gpon_rx_validate(&saved));
    luna_rx_epoch=~(u64)0-1;
    luna_rx_binding_set(85,4095,true);
    CHECK(rx_snapshot_now(85,&binding) && binding.version==~(u64)0);
    luna_rx_binding_set(85,4095,true);
    CHECK(!luna_gpon_rx_validate(&binding));
    CHECK(!rx_snapshot_now(85,&binding));
    luna_rx_binding_set(85,1,true);
    CHECK(!rx_snapshot_now(85,&binding));
}

#ifdef HG1_RX_THREADS
static pthread_barrier_t binding_barrier;
static void *binding_writer(void *unused)
{
    (void)unused;
    (void)pthread_barrier_wait(&binding_barrier);
    for(unsigned i=2;i<=20001;i++) luna_rx_binding_set(85,i&1?123:234,true);
    return NULL;
}
static void binding_concurrency(void)
{
    reset(); rx_binding_reset(); luna_rx_binding_set(85,123,true);
    CHECK(!pthread_barrier_init(&binding_barrier,NULL,2));
    pthread_t writer;
    CHECK(!pthread_create(&writer,NULL,binding_writer,NULL));
    (void)pthread_barrier_wait(&binding_barrier);
    for(unsigned i=0;i<20000;i++) {
        struct luna_rx_binding b;
        bool accepted=rx_snapshot_now(85,&b);
        CHECK(!accepted || b.gem==(b.version&1?123:234));
        CHECK(!accepted || (b.version && b.version<=20001));
    }
    CHECK(!pthread_join(writer,NULL));
    CHECK(!pthread_barrier_destroy(&binding_barrier));
    struct luna_rx_binding b;
    CHECK(rx_snapshot_now(85,&b) && b.version==20001 && b.gem==123);
    puts("RX binding: 20000 concurrent publications and 20000 snapshot attempts passed");
}
#endif

#ifndef HG1_RX_BEFORE
static void admission_paths(void)
{
    u8 frame[96], req[OMCI_LEN];
    for (unsigned napi = 0; napi < 2; napi++) {
        reset(); ethernet(frame); data_admitted=false;
        packet(frame,96,0,2,0,1); drain(napi);
        CHECK(!wan_frames && !lan_frames && !omci_frames && !notes && !untags);
        CHECK(wan.stats.rx_dropped==1);
        /* Recovery can resume on the same ring without leaking or reusing an skb. */
        data_admitted=true; rearms=unmaps=0;
        packet(frame,96,0,2,0,1); drain(napi);
        CHECK(wan_frames==1 && !lan_frames);
        reset(); ethernet(frame); data_admitted=false;
        packet(frame,96,0,0,0,0); drain(napi);
        CHECK(lan_frames==1 && !wan_frames);
        reset(); omci_create(req); data_admitted=false;
        packet(req,48,0x4000,2,0,64); drain(napi);
        CHECK(omci_frames==1 && replies==1 && !wan_frames && !lan_frames);
    }
}

static void stream_fields(void)
{
    struct luna_rx_layout invalid={0};
    CHECK(luna_gmac_rx_pon_sid(NULL,~0u,~0u)==~0u);
    CHECK(luna_gmac_rx_pon_sid(&invalid,0,0)==~0u);
    invalid.sid_bits=8;CHECK(luna_gmac_rx_pon_sid(&invalid,0,0)==~0u);
    invalid.sid_bits=7;invalid.sid_lsb=26;CHECK(luna_gmac_rx_pon_sid(&invalid,0,0)==~0u);
    for(unsigned source=0;source<16;source++)for(unsigned stream=0;stream<128;stream++) {
        u32 w2=0x8001abcd|(stream<<20),w3=(source<<28)|0x003ec000;
        CHECK(luna_gmac_rx_pon_sid(&luna_rx_layout_rtl9602c,w2,w3)==stream);
        CHECK(luna_gmac_rx_src_port(&luna_rx_layout_rtl9602c,w3)==source);
        /* The second die retains its original, distinct metadata layout. */
        CHECK(luna_gmac_rx_pon_sid(&luna_rx_layout_rtl9603cvd,~0u,
                                  (stream<<22)|(source<<16))==stream);
    }
    /* Literal native big-endian words from an independent descriptor vector. */
    const u8 bytes[]={0x85,0x51,0,0,0x2a,0xbf,0xa0,0};
    u32 w2=(u32)bytes[0]<<24|(u32)bytes[1]<<16|(u32)bytes[2]<<8|bytes[3];
    u32 w3=(u32)bytes[4]<<24|(u32)bytes[5]<<16|(u32)bytes[6]<<8|bytes[7];
    CHECK(luna_gmac_rx_pon_sid(&luna_rx_layout_rtl9602c,w2,w3)==85);
    CHECK(luna_gmac_rx_src_port(&luna_rx_layout_rtl9602c,w3)==2);
}
#endif

static void number(unsigned int n)
{
    char s[16]; unsigned int i=sizeof(s)-1;
    s[i]=0;
    do { s[--i]='0'+n%10; n/=10; } while(n);
    puts(s+i);
}

static void policy_receive_cases(void)
{
    u8 frame[96];
    for(unsigned u=0;u<2;u++) for(unsigned insert=0;insert<2;insert++)
        for(unsigned fault=0;fault<5;fault++) for(unsigned napi=0;napi<2;napi++) {
            reset();hg1_vlan_passthrough=false;
            packet_policy_init(u?329:11,700,42,insert);packet_policy_frame(frame,true,500);
            luna_rx_binding_set(42,fault==2?701:700,true);
            if(fault==1)omci_runtime_withdraw(&packet_runtime);
            packet_fault=fault;
            packet(frame,64,0,2,0,42);drain(napi);
            CHECK(!lan_frames && !omci_frames && !untags);
            CHECK(wan_frames==(unsigned)!fault && wan.stats.rx_dropped==(unsigned)!!fault);
            if(!fault) {
                CHECK(delivered_len==64-4*insert);
                CHECK(!memcmp(delivered,frame,12));
                if(!insert) {
                    CHECK(delivered[12]==0x81 && delivered[13]==0);
                    CHECK(delivered[14]==0x60 && delivered[15]==100);
                }
                CHECK(!memcmp(delivered+(insert?12:16),frame+16,48));
            }
        }
    reset();hg1_vlan_passthrough=false;
    packet_policy_init(11,0,0,false);packet_policy_frame(frame,true,500);
    luna_rx_binding_set(0,0,true);packet(frame,64,0,2,0,0);drain(true);
    CHECK(wan_frames==1 && delivered[15]==100);
    reset();hg1_vlan_passthrough=true;
    packet_policy_wire_init(700,42);
    packet_policy_frame(frame,true,500);
    luna_rx_binding_set(42,700,true);packet(frame,64,0,2,0,42);drain(true);
    CHECK(wan_frames==1 && delivered_len==64 && !memcmp(frame,delivered,64) && !packet_writes);
    rearms=unmaps=0;
    luna_rx_binding_set(43,701,true);packet(frame,64,0,2,0,43);drain(true);
    CHECK(wan_frames==1 && wan.stats.rx_dropped==1);
    memset(&packet_runtime,0,sizeof(packet_runtime));
}

static void receive_only_paths(void)
{
    u8 frame[96];
    for(unsigned napi=0;napi<2;napi++) for(unsigned flow=0;flow<128;flow++) {
        reset();ethernet(frame);data_admitted=false;receive_only_admitted=true;
        packet(frame,96,0,2,0,flow);drain(napi);
        CHECK(wan_frames==1 && !lan_frames && !omci_frames);
        CHECK(delivered_len==96 && !memcmp(frame,delivered,96));
        CHECK(!luna_gpon_data_ready() && !untags);
        rearms=unmaps=0;luna_rx_binding_set(flow,0,false);
        packet(frame,96,0,2,0,flow);drain(napi);
        CHECK(wan_frames==1 && wan.stats.rx_dropped==1);
        reset();ethernet(frame);data_admitted=false;receive_only_admitted=false;
        packet(frame,96,0,2,0,flow);drain(napi);CHECK(!wan_frames);
    }
}

int main(void)
{
    packet_paths(); descriptor_lifetime(); binding_paths();receive_only_paths();
#ifdef HG1_RX_THREADS
    binding_concurrency();
#endif
#ifndef HG1_RX_BEFORE
    stream_fields(); admission_paths();
    policy_receive_cases();
#endif
#ifdef HG1_RX_RETIRE
    completed_retirement();
#endif
    puts("HG1 actual RX packet and OMCI boundary: PASS; assertions / scenarios:");
    number(checks); number(scenarios);
    return 0;
}
