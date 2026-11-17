/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Actual terminal MAC owner and NAPI/re-kick bodies; modeled kernel edges. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
typedef uint32_t u32;
typedef uint16_t u16;
static unsigned checks,cases;
#define CHECK(x) do { checks++; assert(x); } while(0)
#define BIT(n) (1u<<(n))
#define READ_ONCE(x) (x)
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define dev_warn(...) ((void)0)
#define dev_info(...) ((void)0)
#define R_ISR 0x10
#define R_ISR1 0x14
#define R_IMR 0x18
#define R_IMR0 0x1c
#define R_IO_CMD 0x20
#define R_IO_CMD1 0x24
#define IMR_RX_BITS 3
#define IMR0_TX_BITS 12
#define D_OWN BIT(31)
#define msecs_to_jiffies(x) (x)
#define time_after(a,b) ((long)((b)-(a))<0)
struct mutex { bool held; };
struct work_struct { bool initialized,pending,disabled; };
struct timer_list { bool initialized,active,dead; };
struct napi_struct { bool enabled,scheduled; };
struct net_device { void *priv; bool carrier,stopped; };
struct platform_device { struct net_device *ndev; };
struct descriptor { u32 opts1; };
struct rtl9602c_eth {
    struct mutex shutdown_lock;
    unsigned tx_lock;
    bool terminal,closing,shutdown_done,hw_up,in_recovery;
    int recovery_error,irq;
    struct net_device *ndev,*wan_ndev;
    void *dev,*base,*loop,*fo;
    struct work_struct recover_work,l34_retire_work;
    struct napi_struct napi;
    struct timer_list poll_timer;
    struct { struct descriptor *ring; unsigned head; } rxq[2];
    unsigned n_rxq,dbg_poll,dbg_ctl_rx,dbg_rx_repoll;
    struct descriptor *tx_ring,*otx_ring;
    unsigned tx_head,tx_dirty,otx_head,otx_dirty,stall_lastdirty,stall_level;
    unsigned long stall_since;
};
static struct rtl9602c_eth ep;
static struct net_device lan,wan;
static struct descriptor desc[4];
static u32 mmio[16];
static unsigned tx_depth,gpon_stops,loop_stops,work_stops,timer_stops;
static unsigned irq_disables,irq_frees,napi_disables,hw_stops,mmio_writes,rekicks;
static unsigned offload_stops,scheduled,sequence,gpon_at,terminal_at,hw_at;
static int gpon_error;
static bool irq_disabled,recover_done,complete_terminal,complete_recovery,rx_ready;
static unsigned long jiffies;
static bool tx_recover=true,tx_softrearm=true;
static unsigned omci_tx_ring;
static void mutex_lock(struct mutex *m) { CHECK(!m->held);m->held=true; }
static void mutex_unlock(struct mutex *m) { CHECK(m->held);m->held=false; }
#define spin_lock_irqsave(p,f) do { (f)=0;CHECK(!tx_depth);tx_depth++; } while(0)
#define spin_unlock_irqrestore(p,f) do { CHECK(tx_depth==1);tx_depth--; } while(0)
static void netif_tx_disable(struct net_device *n)
{
    CHECK(ep.terminal && ep.closing && !tx_depth);terminal_at=++sequence;n->stopped=true;
}
static void netif_carrier_off(struct net_device *n) { n->carrier=false; }
static int luna_gpon_shutdown(void)
{
    CHECK(!tx_depth && ep.shutdown_lock.held);gpon_stops++;gpon_at=++sequence;return gpon_error;
}
static void luna_loop_shutdown(void *p) { CHECK(ep.terminal && terminal_at);loop_stops++; }
static void disable_work_sync(struct work_struct *w)
{
    CHECK(!tx_depth && w->initialized && ep.terminal);w->pending=false;w->disabled=true;work_stops++;
    if (w==&ep.recover_work) recover_done=true;
}
static void rtl9602c_offload_retire_stop(struct rtl9602c_eth *e)
{
    CHECK(recover_done && e->terminal);offload_stops++;
}
static void timer_shutdown_sync(struct timer_list *t)
{
    CHECK(recover_done && t->initialized);t->active=false;t->dead=true;timer_stops++;
}
static void rtl9602c_hw_stop(struct rtl9602c_eth *e)
{
    CHECK(e->terminal && tx_depth && !e->in_recovery && !e->recovery_error);
    CHECK(e->poll_timer.dead && gpon_at<terminal_at);hw_stops++;hw_at=++sequence;
}
static void disable_irq(int irq)
{
    CHECK(irq>0 && irq==ep.irq && !irq_disabled && hw_at);irq_disabled=true;irq_disables++;
}
static void free_irq(int irq,void *cookie)
{
    CHECK(irq>0 && irq==ep.irq && cookie==&ep && irq_disabled);
    CHECK(!ep.napi.enabled && !ep.poll_timer.active);irq_frees++;
}
static void napi_disable(struct napi_struct *n)
{
    CHECK(n->enabled && (! (ep.irq>0) || irq_disabled));n->enabled=false;n->scheduled=false;napi_disables++;
}
static void *netdev_priv(struct net_device *n) { return n->priv; }
static struct net_device *platform_get_drvdata(struct platform_device *p) { return p->ndev; }
static int rtl9602c_eth_rx(struct rtl9602c_eth *e,void *q,int budget,bool napi) { return 0; }
static void rtl9602c_eth_tx_reclaim(struct rtl9602c_eth *e) { CHECK(tx_depth); }
static void rtl9602c_eth_omci_reclaim(struct rtl9602c_eth *e) { CHECK(tx_depth); }
static unsigned tx_slot(struct rtl9602c_eth *e,unsigned n) { return n%2; }
static unsigned otx_slot(struct rtl9602c_eth *e,unsigned n) { return n%2; }
static unsigned ep_rd(struct rtl9602c_eth *e,unsigned r) { return mmio[r/4]; }
static void ep_wr(struct rtl9602c_eth *e,unsigned r,unsigned v)
{
    CHECK(tx_depth && !ep.terminal && !ep.in_recovery);mmio[r/4]=v;mmio_writes++;
    if (r==R_IO_CMD || r==R_IO_CMD1) rekicks++;
}
static u16 ioread16(void *p) { return *(u16 *)p; }
static void iowrite16(u16 v,void *p)
{
    CHECK(tx_depth && !ep.terminal && !ep.in_recovery);*(u16 *)p=v;mmio_writes++;
}
static bool rtl9602c_omci_doorbell(unsigned a,unsigned b,unsigned *h,u32 *mask)
{ *h=0;*mask=1;return false; }
static bool napi_complete_done(struct napi_struct *n,int work)
{
    n->scheduled=false;
    /* Model shutdown/recovery winning after NAPI relinquishes ownership. */
    if (complete_terminal) ep.terminal=true;
    if (complete_recovery) ep.in_recovery=true;
    return true;
}
static bool luna_rx_ready(struct descriptor *r,unsigned h) { return rx_ready; }
static void napi_schedule(struct napi_struct *n)
{
    CHECK(tx_depth && !ep.terminal && !ep.in_recovery);n->scheduled=true;
}
static void schedule_work(struct work_struct *w)
{ if (!w->disabled) { w->pending=true;scheduled++; } }

#define rtl9602c_nic_shutdown_pon luna_gpon_shutdown
#include "production_nic_shutdown.inc"

static void reset_case(unsigned state,bool flow)
{
    cases++;memset(&ep,0,sizeof(ep));memset(mmio,0,sizeof(mmio));memset(desc,0,sizeof(desc));
    lan=(struct net_device){.priv=&ep,.carrier=true};wan=lan;
    ep.ndev=&lan;ep.wan_ndev=&wan;ep.base=mmio;ep.loop=&ep;ep.fo=flow?&ep:NULL;
    ep.recover_work.initialized=true;ep.recover_work.pending=true;
    ep.l34_retire_work.initialized=flow;ep.l34_retire_work.pending=flow;
    ep.irq=(state==3 || state==5)?-1:7;
    ep.hw_up=state>=2;
    ep.in_recovery=state==1 || state>=4;
    ep.recovery_error=ep.in_recovery?-ETIMEDOUT:0;
    ep.napi.enabled=ep.hw_up && !ep.in_recovery;
    ep.poll_timer.initialized=ep.hw_up;
    ep.poll_timer.active=ep.hw_up && !ep.in_recovery;
    ep.tx_ring=desc;ep.otx_ring=desc+2;ep.rxq[0].ring=desc;ep.rxq[1].ring=desc+2;ep.n_rxq=2;
    tx_depth=gpon_stops=loop_stops=work_stops=timer_stops=irq_disables=irq_frees=0;
    napi_disables=hw_stops=mmio_writes=rekicks=offload_stops=scheduled=sequence=0;
    gpon_at=terminal_at=hw_at=0;gpon_error=0;
    irq_disabled=ep.hw_up && ep.in_recovery && ep.irq>0;
    recover_done=complete_terminal=complete_recovery=rx_ready=false;
    jiffies=0;omci_tx_ring=0;
}
static void print_count(unsigned n)
{ char b[16];unsigned i=15;b[i]=0;do { b[--i]='0'+n%10;n/=10; } while(n);puts(b+i); }
int main(void)
{
    for (unsigned state=0;state<6;state++) for (unsigned flow=0;flow<2;flow++)
        for (unsigned error=0;error<2;error++) {
            reset_case(state,flow);gpon_error=error?-EIO:0;
            struct descriptor *old_tx=ep.tx_ring,*old_otx=ep.otx_ring;
            struct platform_device p={.ndev=&lan};rtl9602c_eth_shutdown(&p);
            CHECK(ep.shutdown_done && ep.terminal && ep.closing && !tx_depth);
            CHECK(lan.stopped && wan.stopped && !lan.carrier && !wan.carrier);
            CHECK(gpon_stops==1 && loop_stops==1 && offload_stops==1);
            CHECK(ep.recover_work.disabled && !ep.recover_work.pending);
            CHECK(timer_stops==(unsigned)ep.hw_up);
            CHECK(hw_stops==(unsigned)(state==2 || state==3));
            CHECK(napi_disables==hw_stops && irq_disables==(state==2));
            CHECK(irq_frees==(unsigned)(state==2 || state==4));
            CHECK(ep.tx_ring==old_tx && ep.otx_ring==old_otx);
#ifdef CONFIG_GPON_FLOW_OFFLOAD
            CHECK(work_stops==1+flow && ep.l34_retire_work.disabled==(bool)flow);
#else
            CHECK(work_stops==1 && !ep.l34_retire_work.disabled);
#endif
            for (unsigned i=0;i<8;i++) rtl9602c_eth_shutdown(&p);
            CHECK(gpon_stops==1 && loop_stops==1 && timer_stops==(unsigned)ep.hw_up);
            CHECK(irq_frees==(unsigned)(state==2 || state==4));
        }
    for (unsigned fault=0;fault<3;fault++) {
        reset_case(2,false);ep.napi.scheduled=true;
        complete_terminal=fault==1;complete_recovery=fault==2;rx_ready=true;
        CHECK(!rtl9602c_eth_napi_poll(&ep.napi,16));
        CHECK(mmio_writes==(fault?0:4));CHECK(ep.napi.scheduled==!fault);
    }
    reset_case(2,false);ep.terminal=true;ep.tx_head=1;desc[0].opts1=D_OWN;
    unsigned long flags;spin_lock_irqsave(&ep.tx_lock,flags);
    rtl9602c_eth_tx_rekick(&ep);spin_unlock_irqrestore(&ep.tx_lock,flags);
    CHECK(!rekicks && !mmio_writes && !scheduled);
    reset_case(2,false);ep.tx_head=1;desc[0].opts1=D_OWN;
    spin_lock_irqsave(&ep.tx_lock,flags);rtl9602c_eth_tx_rekick(&ep);
    spin_unlock_irqrestore(&ep.tx_lock,flags);CHECK(rekicks==1);
    puts("nic_shutdown assertions / scenarios:");print_count(checks);print_count(cases);
    return 0;
}
