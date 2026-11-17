/* SPDX-License-Identifier: GPL-2.0-only */
/* The production recovery worker executes with DMA, reset-bit and kernel
 * service boundaries. This does not emulate the switch or PON pipeline. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <limits.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef unsigned long dma_addr_t;
#define BIT(n) (1u << (n))
#define D_OWN BIT(31)
#define D_EOR BIT(30)
#define DMA_TO_DEVICE 0
#define ETH_ALEN 6
#define NET_ADDR_SET 3
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define netdev_warn(...) ((void)0)
#define netdev_err(...) ((void)0)
#include "recovery_registers.inc"

static unsigned checks, cases;
#define CHECK(x) do { checks++; assert(x); } while (0)
struct work_struct { unsigned unused; };
struct napi_struct { bool enabled; };
struct timer_list { bool active; };
struct net_device {
    void *priv;
    bool running, stopped, carrier;
    u8 dev_addr[ETH_ALEN];
    unsigned addr_assign_type;
};
struct sk_buff { bool freed; };
struct descriptor { u32 opts1, addr, opts2, opts3; };
struct rtl9602c_rxq { struct descriptor *ring; unsigned n, head; u8 *retired; };
struct rtl9602c_eth {
    struct work_struct recover_work;
    struct net_device *ndev, *wan_ndev;
    struct napi_struct napi;
    struct timer_list poll_timer;
    unsigned tx_lock;
    bool terminal, closing, hw_up, in_recovery;
    bool hg1_policy_incomplete;
    int recovery_error, irq;
    u32 dbg_tx_recover;
    unsigned long stall_since;
    unsigned tx_head, tx_dirty, otx_head, otx_dirty, tx_rot, otx_rot, n_rxq;
    void *base, *dev, *loop;
    struct descriptor *tx_ring, *otx_ring;
    struct sk_buff *tx_skb[TX_RING_SIZE], *otx_skb[OTX_RING_SIZE];
    dma_addr_t tx_buf_dma[TX_RING_SIZE], otx_buf_dma[OTX_RING_SIZE];
    unsigned tx_buf_len[TX_RING_SIZE], otx_buf_len[OTX_RING_SIZE];
    struct rtl9602c_rxq rxq[2];
};
static struct rtl9602c_eth ep, *ep_ptr=&ep;
static struct net_device lan, wan;
static struct descriptor tx[TX_RING_SIZE], otx[OTX_RING_SIZE], rx[2][4];
static struct descriptor old_tx[TX_RING_SIZE], old_otx[OTX_RING_SIZE], old_rx[2][4];
static u8 retired_flags[2][4];
static struct sk_buff packets[3];
static u8 mmio[0x1440];
static bool locked, worker_mode, hardware_busy, irq_enabled, reset_held;
static unsigned recover_rst, polls, elapsed_us, clear_after, writes;
static unsigned begins, ends, stops, programs, aligns, cycles, pbos;
static unsigned disables, enables, unmaps, frees, wakes, arms, starts, identities;
static unsigned live_dma;
static int begin_error;
static unsigned long jiffies=17;
static int bosa_lock;
static bool bosa_mutex_held, luna_driver_ready=true, luna_stopping, luna_hg1=true;
static bool stop_on_lock;
static bool luna_aes_arm_valid, luna_aes_parked;
static bool luna_nic_reset_pending, data_admitted, qos_active, restore_qos;
static unsigned huawei_begins, quiesces;
static struct timer_list gpon_fsm_timer;

static void lock(void) { CHECK(!locked); locked=true; }
static void unlock(void) { CHECK(locked); locked=false; }
#define spin_lock_irqsave(p,f) do { (f)=0; lock(); } while (0)
#define spin_unlock_irqrestore(p,f) do { (void)(f); unlock(); } while (0)
static void closed(void)
{
#ifndef HG1_RECOVERY_BEFORE
    CHECK(ep.closing && ep.in_recovery);
#endif
}
static void iowrite8(u8 value, void *address)
{
    CHECK(address==mmio+0x3b && value==0x0b && !locked);
    if(worker_mode) {
        closed();
        CHECK(stops==1 && !ep.napi.enabled && !ep.poll_timer.active && reset_held);
    }
    hardware_busy=true; writes++; elapsed_us=0;
}
static u8 ioread8(void *address)
{
    CHECK(address==mmio+0x3b && writes==1 && !locked);
    polls++;
    if(elapsed_us>=clear_after) hardware_busy=false;
    return hardware_busy?0x0b:0x0a;
}
static void udelay(unsigned us) { CHECK(us==1 && !locked); elapsed_us+=us; }
static void optical_lock(void)
{
    CHECK(!locked && !bosa_mutex_held); begins++;
    bosa_mutex_held=reset_held=true;
    if(stop_on_lock) luna_stopping=true;
}
static void optical_unlock(void)
{
    CHECK(!locked && bosa_mutex_held && reset_held);
    bosa_mutex_held=reset_held=false;
}
#define mutex_lock(p) do { (void)(p); optical_lock(); } while(0)
#define mutex_unlock(p) do { (void)(p); optical_unlock(); } while(0)
#define lockdep_assert_held(p) do { (void)(p); CHECK(bosa_mutex_held); } while(0)
#define timer_pending(p) ((p)->active)
#define msecs_to_jiffies(n) ((unsigned long)(n))
#define pr_warn(...) ((void)0)
static void luna_fsm_stop(void) { CHECK(bosa_mutex_held); gpon_fsm_timer.active=false; }
static void luna_data_suspend(void)
{ CHECK(bosa_mutex_held && !luna_aes_arm_valid && !luna_aes_parked); data_admitted=false; }
static int luna_data_offload_quiesce(bool wait)
{ CHECK(bosa_mutex_held && wait); quiesces++; return begin_error; }
static void hg1_huawei_nic_reset_begin(void)
{
    CHECK(bosa_mutex_held && !luna_nic_reset_pending);
    huawei_begins++; restore_qos=qos_active; qos_active=false;
}
static void hg1_huawei_nic_reset_end(void)
{
    CHECK(!locked && bosa_mutex_held);
    if(worker_mode) {
        CHECK(!hardware_busy && programs==1);
        CHECK(ep.napi.enabled && ep.poll_timer.active && !ep.closing && !ep.in_recovery);
    }
    if(restore_qos) qos_active=true;
    restore_qos=false; ends++;
}
static void gpon_timer_arm(struct timer_list *t, unsigned long when)
{
    CHECK(t==&gpon_fsm_timer && !t->active && when==jiffies+50 && bosa_mutex_held);
    t->active=true;
}
#define mod_timer gpon_timer_arm
#include "gpon_reset.inc"
#undef mod_timer
static void netif_stop_queue(struct net_device *d) { closed(); d->stopped=true; }
static void netif_wake_queue(struct net_device *d)
{
    CHECK(d->running && !ep.closing && !ep.in_recovery && !hardware_busy);
    d->stopped=false; wakes++;
}
static inline bool netif_running(struct net_device *d) { return d->running; }
static inline void netif_carrier_off(struct net_device *d) { d->carrier=false; }
static void netif_carrier_on(struct net_device *d) { d->carrier=true; }
static void netif_start_queue(struct net_device *d) { d->stopped=false; }
static void napi_disable(struct napi_struct *n) { closed(); CHECK(n->enabled); n->enabled=false; }
static void napi_enable(struct napi_struct *n)
{
    CHECK(!n->enabled && !hardware_busy && programs==1); n->enabled=true;
}
static void timer_delete_sync(struct timer_list *t) { closed(); CHECK(t->active); t->active=false; }
static void mod_timer(struct timer_list *t, unsigned long when)
{
    CHECK(!t->active && when==jiffies+1 && !hardware_busy && programs==1);
    t->active=true; arms++;
}
static void disable_irq(int n) { CHECK(n==ep.irq && n>0 && irq_enabled); irq_enabled=false; disables++; }
static void enable_irq(int n)
{
    CHECK(n==ep.irq && n>0 && !irq_enabled && ep.napi.enabled && !ep.in_recovery);
    irq_enabled=true; enables++;
}
static void rtl9602c_hw_stop(struct rtl9602c_eth *e)
{
    closed(); CHECK(locked && !e->napi.enabled && !e->poll_timer.active);
#ifndef HG1_RECOVERY_BEFORE
    CHECK(e->irq<=0 || !irq_enabled);
#endif
    stops++;
}
static void rtl9602c_ipsel_cycle(void)
{
    closed(); CHECK(!locked && stops==1 && !irq_enabled);
    cycles++; hardware_busy=false;
}
static void dma_unmap_single(void *dev, dma_addr_t addr, unsigned len, unsigned dir)
{
    CHECK(!hardware_busy && locked && reset_held);
    CHECK(addr>=1 && addr<=3 && len==64+addr && dir==DMA_TO_DEVICE);
    CHECK(live_dma & BIT(addr-1)); live_dma &= ~BIT(addr-1); unmaps++;
}
static void dev_kfree_skb_any(struct sk_buff *s)
{
    CHECK(!hardware_busy && locked && s>=packets && s<packets+3 && !s->freed);
    s->freed=true; frees++;
}
static void wmb(void) { CHECK(locked && !hardware_busy); }
static void rtl9602c_hw_program(struct rtl9602c_eth *e)
{
    CHECK(locked && !hardware_busy && !live_dma && e->closing && e->in_recovery);
    CHECK(e->tx_head==e->tx_dirty && e->otx_head==e->otx_dirty);
    for(unsigned i=0;i<TX_RING_SIZE;i++) CHECK(tx[i].opts1==(i==TX_RING_SIZE-1?D_EOR:0));
    for(unsigned i=0;i<OTX_RING_SIZE;i++) CHECK(otx[i].opts1==(i==OTX_RING_SIZE-1?D_EOR:0));
    for(unsigned k=0;k<e->n_rxq;k++) {
        CHECK(!e->rxq[k].head);
        for(unsigned i=0;i<4;i++) { CHECK(rx[k][i].opts1==(D_OWN|RX_BUF_SIZE|(i==3?D_EOR:0))); CHECK(!retired_flags[k][i]); }
    }
    programs++;
}
static void rtl9602c_tx_align(struct rtl9602c_eth *e) { CHECK(locked && programs==1); aligns++; }
/* The ingress suite executes this helper's actual body and DMA barrier.
 * This boundary checks the reset worker reaches it only after DMA stops. */
static void rtl9602c_eth_rx_return(struct rtl9602c_eth *e,struct rtl9602c_rxq *q,
                                 unsigned i,struct sk_buff *fresh,dma_addr_t dma)
{
    CHECK(locked && bosa_mutex_held && !gpon_fsm_timer.active && !hardware_busy);
    CHECK(!e->napi.enabled && !e->poll_timer.active && !fresh && !dma && i<q->n);
    q->retired[i]=0;
    q->ring[i].opts1=D_OWN|RX_BUF_SIZE|(i==q->n-1?D_EOR:0);
}
static void gpon_pbo_init(void) { CHECK(!locked && programs==1); pbos++; }
static void *netdev_priv(struct net_device *d) { return d->priv; }
static int rtl9602c_eth_hw_start(struct rtl9602c_eth *e) { starts++; e->hw_up=true; return 0; }
static void luna_mib_phy_reapply(struct net_device *d) { CHECK(starts==1); }
static void luna_loop_start(void *p) { CHECK(starts==1); }
static bool is_valid_ether_addr(const u8 *address) { return address[0]!=0; }
static void rtl9602c_wan_mac(u8 *dst, const u8 *src) { memcpy(dst,src,ETH_ALEN); dst[5]++; }
static void eth_hw_addr_set(struct net_device *d, const u8 *address) { memcpy(d->dev_addr,address,ETH_ALEN); }
static void luna_omci_set_wan_mac(const u8 *address) { identities++; }

#define rtl9602c_nic_reset_begin luna_gpon_nic_reset_begin
#define rtl9602c_nic_reset_done(started) \
    ((started) ? luna_gpon_nic_reset_end() : luna_gpon_nic_reset_abort())
#define rtl9602c_pon_notify(fn, ...) fn(__VA_ARGS__)
#define rtl9602c_pon_present() true
#include "driver_recovery.inc"

static void reset(unsigned rotation)
{
    memset(&ep,0,sizeof(ep)); memset(&lan,0,sizeof(lan)); memset(&wan,0,sizeof(wan));
    memset(packets,0,sizeof(packets));
    memset(tx,0xa5,sizeof(tx)); memset(otx,0x96,sizeof(otx)); memset(rx,0x5a,sizeof(rx));
    ep.ndev=&lan; ep.wan_ndev=&wan; ep.base=mmio;
    lan.priv=&ep; wan.priv=&ep_ptr; lan.running=wan.running=true;
    lan.carrier=wan.carrier=true;
    ep.hw_up=true; ep.napi.enabled=ep.poll_timer.active=true; ep.stall_since=7;
    ep.tx_ring=tx; ep.otx_ring=otx; ep.n_rxq=2;
    ep.tx_rot=rotation%TX_RING_SIZE; ep.otx_rot=rotation%OTX_RING_SIZE;
    ep.tx_dirty=TX_RING_SIZE-1; ep.tx_head=TX_RING_SIZE+1;
    ep.otx_dirty=OTX_RING_SIZE-1; ep.otx_head=OTX_RING_SIZE;
    unsigned a=tx_slot(&ep,ep.tx_dirty), b=tx_slot(&ep,ep.tx_dirty+1), c=otx_slot(&ep,ep.otx_dirty);
    ep.tx_skb[a]=&packets[0]; ep.tx_skb[b]=&packets[1]; ep.otx_skb[c]=&packets[2];
    ep.tx_buf_dma[a]=1; ep.tx_buf_dma[b]=2; ep.otx_buf_dma[c]=3;
    ep.tx_buf_len[a]=65; ep.tx_buf_len[b]=66; ep.otx_buf_len[c]=67;
    memset(retired_flags,1,sizeof(retired_flags));
    for(unsigned k=0;k<2;k++) ep.rxq[k]=(struct rtl9602c_rxq){rx[k],4,2,retired_flags[k]};
    memcpy(old_tx,tx,sizeof(tx)); memcpy(old_otx,otx,sizeof(otx)); memcpy(old_rx,rx,sizeof(rx));
    locked=false; worker_mode=true; hardware_busy=true; irq_enabled=false; reset_held=false;
    CHECK(!bosa_mutex_held);
    luna_driver_ready=luna_hg1=true; stop_on_lock=luna_stopping=luna_nic_reset_pending=false;
    luna_aes_arm_valid=luna_aes_parked=true;
    gpon_fsm_timer.active=data_admitted=qos_active=true; restore_qos=false;
    huawei_begins=quiesces=0;
    recover_rst=1; clear_after=0; begin_error=0; live_dma=7;
    polls=elapsed_us=writes=begins=ends=stops=programs=aligns=cycles=pbos=0;
    disables=enables=unmaps=frees=wakes=arms=starts=identities=0;
}
static void retained(void)
{
    for(unsigned k=0;k<2;k++) for(unsigned i=0;i<4;i++) CHECK(retired_flags[k][i]==1);
    CHECK(live_dma==7 && !unmaps && !frees && !programs && !aligns && !ends && !arms && !wakes);
    CHECK(!memcmp(old_tx,tx,sizeof(tx)) && !memcmp(old_otx,otx,sizeof(otx)) && !memcmp(old_rx,rx,sizeof(rx)));
    CHECK(ep.tx_dirty==TX_RING_SIZE-1 && ep.tx_head==TX_RING_SIZE+1);
    CHECK(ep.otx_dirty==OTX_RING_SIZE-1 && ep.otx_head==OTX_RING_SIZE);
    CHECK(!packets[0].freed && !packets[1].freed && !packets[2].freed && !ep.dbg_tx_recover);
}
static void timeout_cases(void)
{
    for(unsigned irq=0;irq<2;irq++) for(unsigned present=0;present<2;present++) {
        reset(7); clear_after=UINT_MAX;
        ep.irq=irq?26:-1; irq_enabled=irq;
        if(!present) ep.wan_ndev=NULL;
        rtl9602c_eth_recover_work(&ep.recover_work);
        retained();
        CHECK(ep.recovery_error==-ETIMEDOUT && ep.in_recovery && ep.closing);
        CHECK(!bosa_mutex_held && !reset_held && luna_nic_reset_pending);
        CHECK(!gpon_fsm_timer.active && !data_admitted && !qos_active && restore_qos);
        CHECK(!ep.napi.enabled && !ep.poll_timer.active && !irq_enabled && !lan.carrier);
        CHECK(wan.carrier==(bool)!present && lan.stopped && wan.stopped==(bool)present);
        CHECK(begins==1 && stops==1 && writes==1 && polls==1001 && elapsed_us==1000);
        CHECK(disables==irq && !enables && !cycles && !pbos);
        /* Repeating recovery or opening either interface cannot acknowledge
         * the failed reset, overwrite the retained rings, or restart queues. */
        rtl9602c_eth_recover_work(&ep.recover_work);
        CHECK(rtl9602c_eth_open(&lan)==-ETIMEDOUT);
        CHECK(rtl9602c_eth_wan_open(&wan)==-ETIMEDOUT);
        CHECK(!starts && !identities && polls==1001 && begins==1);
        retained(); cases++;
    }
}
#ifdef HG1_NIC_ABORT_SUPPORT
static void reset_scope_cases(void)
{
    reset(0); worker_mode=false;
    CHECK(!luna_gpon_nic_reset_begin() && bosa_mutex_held && luna_nic_reset_pending);
    CHECK(huawei_begins==1 && restore_qos && !gpon_fsm_timer.active && !data_admitted);
    luna_gpon_nic_reset_abort();
    CHECK(!bosa_mutex_held && luna_nic_reset_pending && restore_qos && !ends);
    /* An unrelated resume and a refused retry must not reopen the poller or
     * consume the Huawei restore obligation from the accepted transaction. */
    mutex_lock(&bosa_lock); luna_resume_poll(); mutex_unlock(&bosa_lock);
    CHECK(!gpon_fsm_timer.active && !qos_active);
    begin_error=-EIO;
    CHECK(luna_gpon_nic_reset_begin()==-EIO && !bosa_mutex_held);
    CHECK(luna_nic_reset_pending && !gpon_fsm_timer.active && huawei_begins==1 && restore_qos);
    begin_error=0;
    CHECK(!luna_gpon_nic_reset_begin() && bosa_mutex_held && huawei_begins==1);
    luna_gpon_nic_reset_abort();
    CHECK(!bosa_mutex_held && luna_nic_reset_pending && restore_qos && !ends);
    CHECK(!luna_gpon_nic_reset_begin() && huawei_begins==1);
    luna_gpon_nic_reset_end();
    CHECK(!bosa_mutex_held && !luna_nic_reset_pending && gpon_fsm_timer.active);
    CHECK(!data_admitted && qos_active && !restore_qos && ends==1); cases++;
    for(unsigned ready=0;ready<2;ready++) for(unsigned pending=0;pending<2;pending++)
    for(unsigned active=0;active<2;active++) for(unsigned late=0;late<2;late++) {
        reset(0); worker_mode=false; begin_error=-EIO;
        luna_driver_ready=ready; luna_nic_reset_pending=pending;
        restore_qos=pending; qos_active=!pending;
        gpon_fsm_timer.active=active;
        luna_stopping=!late; stop_on_lock=late;
        CHECK(luna_gpon_nic_reset_begin()==-ESHUTDOWN);
        CHECK(luna_stopping && !bosa_mutex_held && !reset_held && begins==1);
        CHECK(!quiesces && !huawei_begins && !ends);
        CHECK(luna_nic_reset_pending==!!pending && restore_qos==!!pending && qos_active==!pending);
        CHECK(gpon_fsm_timer.active==!!active && data_admitted);
        CHECK(luna_aes_arm_valid && luna_aes_parked);
        CHECK(!writes && !polls && !programs && !unmaps && !frees); cases++;
    }
    for(unsigned reason=1;reason<3;reason++) {
        reset(0); worker_mode=false;
        if(reason==1) { luna_driver_ready=false; gpon_fsm_timer.active=false; }
        if(reason==2) luna_hg1=false;
        CHECK(!luna_gpon_nic_reset_begin());
        luna_gpon_nic_reset_end();
        CHECK(!bosa_mutex_held && !luna_nic_reset_pending);
        CHECK(gpon_fsm_timer.active==(reason==2));
        CHECK(huawei_begins==(unsigned)(reason!=2)); cases++;
    }
    reset(0); worker_mode=false; begin_error=-ETIMEDOUT;
    CHECK(luna_gpon_nic_reset_begin()==-ETIMEDOUT && !bosa_mutex_held);
    CHECK(!luna_nic_reset_pending && gpon_fsm_timer.active && !huawei_begins);
    cases++;
}
#endif
static void completion_cases(void)
{
    const unsigned times[]={0,1,999,1000};
    for(unsigned t=0;t<4;t++) for(unsigned irq=0;irq<2;irq++) for(unsigned running=0;running<4;running++) {
        reset(t+running); clear_after=times[t]; ep.irq=irq?26:-1; irq_enabled=irq;
        lan.running=running&1; wan.running=running&2;
        rtl9602c_eth_recover_work(&ep.recover_work);
        CHECK(!live_dma && unmaps==3 && frees==3 && programs==1 && aligns==1);
        CHECK(!ep.closing && !ep.in_recovery && !ep.recovery_error && !reset_held);
        CHECK(ep.dbg_tx_recover==1 && !ep.stall_since && ep.napi.enabled && ep.poll_timer.active);
        CHECK(begins==1 && ends==1 && arms==1 && writes==1);
        CHECK(wakes==(unsigned)lan.running+(unsigned)wan.running);
        CHECK(lan.stopped!=lan.running && wan.stopped!=wan.running);
        CHECK(polls==times[t]+1 && elapsed_us==times[t] && !cycles && !pbos);
        CHECK(disables==irq && enables==irq && irq_enabled==(bool)irq);
        cases++;
    }
    reset(1); recover_rst=0; ep.irq=26; irq_enabled=true;
    rtl9602c_eth_recover_work(&ep.recover_work);
    CHECK(cycles==1 && pbos==1 && programs==1 && !writes && !polls && !live_dma && ends==1);
    CHECK(disables==1 && enables==1 && !ep.closing && !ep.in_recovery); cases++;
    reset(2); ep.wan_ndev=NULL;
    rtl9602c_eth_recover_work(&ep.recover_work);
    CHECK(programs==1 && ends==1 && wakes==1 && !live_dma); cases++;
}
static void admission_cases(void)
{
    for(unsigned reason=0;reason<4;reason++) {
        reset(0);
        if(reason==0) ep.closing=true;
        if(reason==1) ep.hw_up=false;
        if(reason==2) begin_error=-EAGAIN;
        if(reason==3) begin_error=-EIO;
        rtl9602c_eth_recover_work(&ep.recover_work);
        retained();
        CHECK(begins==(unsigned)(reason>=2) && !writes && !stops && !polls);
        CHECK(ep.napi.enabled && ep.poll_timer.active && !reset_held); cases++;
    }
    reset(0); ep.terminal=true;
    rtl9602c_eth_recover_work(&ep.recover_work);retained();
    CHECK(!begins && !writes && !stops && !polls);
    CHECK(rtl9602c_eth_open(&lan)==-ESHUTDOWN && rtl9602c_eth_wan_open(&wan)==-ESHUTDOWN);
    CHECK(!starts && !identities);cases++;
    reset(0); ep.in_recovery=true;
    CHECK(rtl9602c_eth_open(&lan)==-EBUSY && rtl9602c_eth_wan_open(&wan)==-EBUSY);
    ep.hg1_policy_incomplete=true;
    CHECK(rtl9602c_eth_open(&lan)==-EIO && rtl9602c_eth_wan_open(&wan)==-EIO);
    ep.hg1_policy_incomplete=false;
    CHECK(!starts && !identities); cases++;
    reset(0); ep.hw_up=false;
    CHECK(!rtl9602c_eth_open(&lan) && starts==1 && ep.hw_up && !lan.stopped && lan.carrier);
    CHECK(!rtl9602c_eth_wan_open(&wan) && identities==1 && !wan.stopped && wan.carrier); cases++;
}
static void number(unsigned n)
{
    char out[16]; unsigned i=sizeof(out)-1; out[i]=0;
    do { out[--i]='0'+n%10; n/=10; } while(n);
    puts(out+i);
}
int main(void)
{
    timeout_cases(); completion_cases(); admission_cases();
#ifdef HG1_NIC_ABORT_SUPPORT
    reset_scope_cases();
#endif
    puts("GMAC recovery ownership: PASS; assertions / scenarios:");
    number(checks); number(cases); return 0;
}
