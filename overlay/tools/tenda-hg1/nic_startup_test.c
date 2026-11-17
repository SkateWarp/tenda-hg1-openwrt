/* SPDX-License-Identifier: GPL-2.0-only */
/* Production startup and GPON mutex helpers, modeled allocation/MMIO edges.
 * The observed reset bit is the existing MAC contract, not a PON drain. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <errno.h>
typedef uint8_t u8;
typedef uint32_t u32;
#define BIT(n) (1u<<(n))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define netdev_warn(...) ((void)0)
#define netdev_err(...) ((void)0)
#define netdev_info(...) ((void)0)
#define pr_warn(...) ((void)0)
#define IRQF_SHARED 1
#define __iomem
#define msecs_to_jiffies(x) ((unsigned long)(x))
#include "startup_registers.inc"
static unsigned checks, cases;
#define CHECK(x) do { checks++; assert(x); } while(0)
struct timer_list { bool active; };
struct napi_struct { bool enabled; };
struct net_device { char name[8]; bool carrier, stopped; };
struct rtl9602c_eth {
    struct net_device *ndev;
    void *base;
    unsigned tx_lock;
    unsigned tx_ring_dma, otx_ring_dma, dummy_ring_dma;
    struct { unsigned ring_dma, n; } rxq[1];
    struct napi_struct napi;
    struct timer_list poll_timer;
    bool terminal, closing, hw_up, in_recovery;
    int recovery_error, irq;
    unsigned dbg_tx_recover;
    unsigned long stall_since;
};
static struct rtl9602c_eth ep;
static struct rtl9602c_eth *g_ep=&ep;
static struct net_device lan;
static u8 mmio[0x1500];
static unsigned long jiffies=17;
static bool gmac_reset, ipmux_soc, ipmux_neteng;
static unsigned omci_tx_ring=4, msr_top;
static int alloc_error, begin_error, switch_error, min_error, irq_error;
static unsigned allocations, frees, programs, stops, resets, polls, elapsed, clear_after;
static bool allocated, published, engine_busy, mutex_held, tx_locked;
static bool luna_nic_reset_pending, luna_driver_ready=true, luna_stopping, luna_hg1=true;
static bool stop_on_lock;
static bool luna_aes_arm_valid, luna_aes_parked;
static bool require_ring_exclusion=true;
static int bosa_lock;
static unsigned begins, ends, huawei_begins;
static bool restore_qos, qos_active;
static struct timer_list gpon_fsm_timer;

static void optical_lock(void) {
    CHECK(!mutex_held && !tx_locked); mutex_held=true; begins++;
    if(stop_on_lock) luna_stopping=true;
}
static void optical_unlock(void) { CHECK(mutex_held && !tx_locked); mutex_held=false; }
#define mutex_lock(p) do { (void)(p); optical_lock(); } while(0)
#define mutex_unlock(p) do { (void)(p); optical_unlock(); } while(0)
#define lockdep_assert_held(p) do { (void)(p); CHECK(mutex_held); } while(0)
#define timer_pending(p) ((p)->active)
static void luna_fsm_stop(void) { CHECK(mutex_held); gpon_fsm_timer.active=false; }
static void luna_data_suspend(void) { CHECK(mutex_held); }
static int luna_data_offload_quiesce(bool wait) { CHECK(wait && mutex_held); return begin_error; }
static void hg1_huawei_nic_reset_begin(void)
{
    CHECK(mutex_held && !luna_nic_reset_pending); huawei_begins++;
    restore_qos=qos_active; qos_active=false;
}
static void hg1_huawei_nic_reset_end(void)
{
    CHECK(mutex_held);
    if(restore_qos) qos_active=true;
    restore_qos=false; ends++;
}
static void gpon_arm(struct timer_list *t,unsigned long when)
{ CHECK(mutex_held && t==&gpon_fsm_timer && when==jiffies+50); t->active=true; }
#define mod_timer gpon_arm
#include "gpon_reset.inc"
#undef mod_timer
static void tx_lock(void) { CHECK(!tx_locked); tx_locked=true; }
static void tx_unlock(void) { CHECK(tx_locked); tx_locked=false; }
#define spin_lock_irqsave(p,f) do { (void)(p); (f)=0; tx_lock(); } while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(p); (void)(f); tx_unlock(); } while(0)
static int rtl9602c_eth_alloc_rings(struct rtl9602c_eth *e)
{
    if(require_ring_exclusion)CHECK(mutex_held && !gpon_fsm_timer.active && luna_nic_reset_pending);
    CHECK(!allocated); allocated=true; allocations++; return alloc_error;
}
static void rtl9602c_eth_free_rings(struct rtl9602c_eth *e)
{
    CHECK(allocated && (!published || !engine_busy));
    if(require_ring_exclusion)CHECK(mutex_held && !gpon_fsm_timer.active && luna_nic_reset_pending);
    allocated=published=false; frees++;
}
static void rtl9602c_hw_stop(struct rtl9602c_eth *e)
{ CHECK(mutex_held && !e->napi.enabled && !e->poll_timer.active); stops++; }
static void rtl9602c_ipsel_cycle(void) { CHECK(mutex_held && !published); engine_busy=false; }
static int rtl9602c_uboot_swcore_bringup(struct rtl9602c_eth *e)
{ CHECK(mutex_held && !published); return switch_error; }
static void rtl9602c_datapath_tables_init(void) { CHECK(mutex_held && !published); }
static void rtl9602c_hw_program(struct rtl9602c_eth *e)
{ CHECK(allocated && mutex_held); published=engine_busy=true; programs++; }
static void rtl9602c_tx_align(struct rtl9602c_eth *e) { CHECK(published); }
static void gpon_pbo_init(void) { CHECK(published && mutex_held); }
static void ep_wr(struct rtl9602c_eth *e,unsigned reg,u32 value)
{
    CHECK(mutex_held && reg<sizeof(mmio));
    if(reg==R_TxFDP1) { CHECK(allocated); published=engine_busy=true; }
}
static u32 ep_rd(struct rtl9602c_eth *e,unsigned reg) { CHECK(reg<sizeof(mmio)); return 0; }
static void iowrite8(u8 value,void *address)
{
    CHECK(address==mmio+R_CMD && mutex_held);
    if(value&BIT(0)) { CHECK(value==0x0b && ep.closing); resets++; elapsed=0; engine_busy=true; }
    else CHECK(value==0x0a);
}
static u8 ioread8(void *address)
{
    CHECK(address==mmio+R_CMD && resets && mutex_held); polls++;
    if(elapsed>=clear_after) engine_busy=false;
    return engine_busy?0x0b:0x0a;
}
static void udelay(unsigned n) { CHECK(n==1); elapsed+=n; }
static void iowrite16(unsigned value,void *address) { CHECK(mutex_held); }
static void iowrite32(u32 value,void *address) { CHECK(mutex_held); }
static unsigned ioread16(void *address) { CHECK(mutex_held); return 0; }
static u32 readl(void *address) { CHECK(false); return 0; }
static void writel(u32 value,void *address) { CHECK(false); }
static unsigned rtl9602c_omci_hwring(unsigned n) { return n; }
static unsigned luna_gmac_rxdesnum_pack(unsigned n,unsigned on,unsigned off) { return 0; }
static unsigned luna_gmac_rxcdo_pack(unsigned n) { return n-1; }
static void rtl9602c_cpu_tag_arm(struct rtl9602c_eth *e) { CHECK(published); }
static int rtl9602c_sw_min_init(struct rtl9602c_eth *e) { CHECK(published); return min_error; }
static void napi_enable(struct napi_struct *n) { CHECK(!n->enabled && published); n->enabled=true; }
static void rtl9602c_eth_isr(void) {}
static int request_irq(int irq,void (*fn)(void),unsigned flags,const char *name,void *cookie)
{ CHECK(irq==26); return irq_error; }
static void rtl9602c_eth_rekick_timer(void) {}
static void rtl9602c_eth_poll(void) {}
static void timer_setup(struct timer_list *t,void (*fn)(void),unsigned flags) { CHECK(!t->active); }
static void mod_timer(struct timer_list *t,unsigned long when) { CHECK(t==&ep.poll_timer); t->active=true; }
static void netif_stop_queue(struct net_device *d) { d->stopped=true; }
static void netif_carrier_off(struct net_device *d) { d->carrier=false; }
#define rtl9602c_nic_reset_begin luna_gpon_nic_reset_begin
#define rtl9602c_nic_reset_done(started) \
    ((started) ? luna_gpon_nic_reset_end() : luna_gpon_nic_reset_abort())
#define rtl9602c_pon_notify(fn, ...) fn(__VA_ARGS__)
#include "driver_startup.inc"
struct seq_file { unsigned texts, recovery; };
static void seq_puts(struct seq_file *s,const char *text) { s->texts++; }
static void seq_printf(struct seq_file *s,const char *fmt,int error,unsigned recoveries) { s->recovery++; }
#include "diagnostic_guard.inc"

/* The family startup fails before publishing DMA addresses. Execute that
 * function too, rather than inferring the other caller from its name. */
struct luna_eth {
    struct net_device *ndev;
    unsigned tx_lock;
    bool terminal, closing, hw_up;
    int irq, diag_left;
    struct napi_struct napi;
    struct timer_list backstop, diag;
    unsigned diag_work;
    void *loop;
};
static struct luna_eth family, *survey_ep;
static int luna_gphy_lock;
static unsigned backstop_ms=100, diag_count, diag_ms;
static int eth_alloc_rings(struct luna_eth *e) {
    require_ring_exclusion=false;int rc=rtl9602c_eth_alloc_rings(&ep);
    require_ring_exclusion=true;return rc;
}
static void eth_free_rings(struct luna_eth *e) {
    require_ring_exclusion=false;rtl9602c_eth_free_rings(&ep);require_ring_exclusion=true;
}
static void eth_hw_stop(struct luna_eth *e) { CHECK(mutex_held && !published); }
static void eth_ipsel_cycle(void) { CHECK(!published); }
static int eth_switch_init(struct luna_eth *e) { return switch_error; }
static void eth_hw_program(struct luna_eth *e) { rtl9602c_hw_program(&ep); }
static void eth_irq(void) {}
static void eth_backstop(void) {}
static void eth_diag_timer(void) {}
static void eth_diag_work(void) {}
static void luna_loop_start(void *loop) {}
#define INIT_WORK(p,fn) ((void)(fn))
/* The family survey mutex is unrelated to the GPON transaction. */
#undef mutex_lock
#undef mutex_unlock
#define mutex_lock(p) do { CHECK((p)==&luna_gphy_lock && mutex_held); } while(0)
#define mutex_unlock(p) do { CHECK((p)==&luna_gphy_lock && mutex_held); } while(0)
#include "family_startup.inc"

static void reset(void)
{
    CHECK(!mutex_held && !tx_locked);
    memset(&ep,0,sizeof(ep)); memset(&lan,0,sizeof(lan)); memset(&family,0,sizeof(family));
    ep.ndev=&lan; ep.base=mmio; ep.irq=-1; ep.rxq[0].n=4;
    family.ndev=&lan; family.irq=-1;
    lan.carrier=true; alloc_error=begin_error=switch_error=min_error=irq_error=0;
    allocations=frees=programs=stops=resets=polls=elapsed=begins=ends=huawei_begins=0;
    allocated=published=engine_busy=luna_nic_reset_pending=restore_qos=false;
    gpon_fsm_timer.active=qos_active=luna_driver_ready=luna_hg1=true; luna_stopping=stop_on_lock=false;
    clear_after=0; gmac_reset=true;
    luna_aes_arm_valid=luna_aes_parked=true;require_ring_exclusion=true;
}
static void success(void)
{
    for(unsigned cold=0;cold<2;cold++) for(unsigned irq=0;irq<3;irq++) {
        reset(); gmac_reset=cold; ep.irq=irq?26:-1; irq_error=irq==2?-EBUSY:0;
        CHECK(!rtl9602c_eth_hw_start(&ep));
        CHECK(ep.hw_up && !ep.closing && allocated && published && engine_busy);
        CHECK(ep.napi.enabled && ep.poll_timer.active && !mutex_held && !luna_nic_reset_pending);
        CHECK(!resets && !frees && ends==1 && gpon_fsm_timer.active && qos_active);
        CHECK(!luna_aes_arm_valid && !luna_aes_parked);
        CHECK(!rtl9602c_eth_stop(&lan) && lan.stopped && !lan.carrier);
        CHECK(!resets && !frees && stops==cold && allocated && ep.hw_up); cases++;
    }
}
static void failures(void)
{
    reset(); alloc_error=-ENOMEM;
    CHECK(rtl9602c_eth_hw_start(&ep)==-ENOMEM && frees==1 && begins==1 && !resets);
    CHECK(!mutex_held && luna_nic_reset_pending && !gpon_fsm_timer.active); cases++;
    reset(); begin_error=-EAGAIN;
    CHECK(rtl9602c_eth_hw_start(&ep)==-EAGAIN && !allocations && !frees && !mutex_held && !luna_nic_reset_pending);
    CHECK(gpon_fsm_timer.active && !resets && !published); cases++;
    for(unsigned ready=0;ready<2;ready++) for(unsigned pending=0;pending<2;pending++)
    for(unsigned late=0;late<2;late++) {
        reset(); begin_error=-EIO; luna_driver_ready=ready;
        luna_nic_reset_pending=restore_qos=pending; qos_active=!pending;
        luna_stopping=!late; stop_on_lock=late;
        CHECK(rtl9602c_eth_hw_start(&ep)==-ESHUTDOWN);
        CHECK(luna_stopping && begins==1 && !mutex_held && !tx_locked);
        CHECK(!allocations && !frees && !published && !programs && !stops && !resets);
        CHECK(luna_nic_reset_pending==!!pending && restore_qos==!!pending && qos_active==!pending);
        CHECK(gpon_fsm_timer.active && luna_aes_arm_valid && luna_aes_parked);
        CHECK(!huawei_begins && !ends); cases++;
    }
    reset(); switch_error=-ENODEV;
    CHECK(rtl9602c_eth_hw_start(&ep)==-ENODEV && frees==1 && !published && !resets);
    CHECK(!mutex_held && luna_nic_reset_pending && !gpon_fsm_timer.active && restore_qos && !ends);
    switch_error=0;
    CHECK(!rtl9602c_eth_hw_start(&ep) && huawei_begins==1 && !luna_nic_reset_pending);
    CHECK(!mutex_held && qos_active && ends==1); cases++;
    const unsigned times[]={0,1,999,1000,UINT_MAX};
    for(unsigned cold=0;cold<2;cold++) for(unsigned t=0;t<5;t++) {
        reset(); gmac_reset=cold; min_error=-EIO; clear_after=times[t];
        CHECK(rtl9602c_eth_hw_start(&ep)==-EIO);
        CHECK(!ep.hw_up && ep.closing && !ep.napi.enabled && !ep.poll_timer.active);
        CHECK(!mutex_held && luna_nic_reset_pending && !gpon_fsm_timer.active && !ends && restore_qos);
        CHECK(resets==1 && stops==cold+1);
        if(times[t]==UINT_MAX) {
            CHECK(ep.recovery_error==-ETIMEDOUT && ep.in_recovery && allocated && !frees && engine_busy);
            CHECK(polls==1001 && elapsed==1000);
        } else {
            CHECK(!ep.recovery_error && !ep.in_recovery && !allocated && frees==1 && !engine_busy);
            CHECK(polls==times[t]+1 && elapsed==times[t]);
            min_error=0;
            CHECK(!rtl9602c_eth_hw_start(&ep) && huawei_begins==1 && qos_active && !mutex_held);
        }
        cases++;
    }
    reset(); switch_error=-ERANGE;
    CHECK(eth_hw_start(&family)==-ERANGE && !published && frees==1 && !mutex_held);
    CHECK(luna_nic_reset_pending && !gpon_fsm_timer.active && !ends && restore_qos); cases++;
}
static void diagnostics(void)
{
    reset(); struct seq_file s={0};
    CHECK(!rtl9602c_ethdump_show(&s,NULL) && s.texts==1 && !s.recovery);
    ep.in_recovery=true; ep.recovery_error=-ETIMEDOUT;
    CHECK(!rtl9602c_ethdump_show(&s,NULL) && s.recovery==1);
    g_ep=NULL;
    CHECK(!rtl9602c_ethdump_show(&s,NULL) && s.texts==2); g_ep=&ep; cases+=3;
}
static void number(unsigned n)
{ char out[16]; unsigned i=sizeof(out)-1; out[i]=0; do { out[--i]='0'+n%10; n/=10; } while(n); puts(out+i); }
int main(void)
{
#ifdef HG1_STARTUP_BEFORE
    bool before=true;
#else
    bool before=false;
#endif
    if(before) {
        /* The predecessor must fail at the actual DMA-free boundary, before
         * later pending-state expectations could mask this defect. */
        reset(); min_error=-EIO;
        CHECK(rtl9602c_eth_hw_start(&ep)==-EIO);
        CHECK(!allocated && !engine_busy);
    } else { success(); failures(); diagnostics(); }
    puts("GMAC startup memory and reset scope: PASS; assertions / scenarios:");
    number(checks); number(cases); return 0;
}
