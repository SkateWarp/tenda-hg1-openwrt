/* SPDX-License-Identifier: GPL-2.0-only */
/* Production withdrawal worker and engine gate with modeled work/MMIO.
 * The native interleaving holds the actual adapter's install exclusion. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <errno.h>
#ifndef HG1_OFFLOAD_MIPS
#include <pthread.h>
struct lock { pthread_mutex_t value; };
#define LOCK_INIT { PTHREAD_MUTEX_INITIALIZER }
static _Thread_local unsigned spin_depth, table_depth;
static pthread_barrier_t install_barrier;
static bool pause_at_install;
#else
struct lock { bool held; };
#define LOCK_INIT { false }
static unsigned spin_depth, table_depth;
#endif
typedef uint32_t u32;
#define BIT(n) (1u << (n))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define IS_ENABLED(x) (x)
#define CONFIG_GPON_FLOW_OFFLOAD 1
#define CONFIG_GPON_FLOW_DIAG 0
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define dev_warn(...) ((void)0)
#define pr_warn(...) ((void)0)
#include "offload_registers.inc"
struct work_struct { void (*fn)(struct work_struct *); bool pending; };
struct rtl9602c_l34 {
    bool ready, inhibited, engine_on, provisioned;
    struct lock lock;
    void *sw;
    unsigned owners, groups;
};
struct rtl9602c_eth {
    struct rtl9602c_l34 l34;
    struct work_struct offload_retire_work;
    struct lock offload_retire_lock;
    bool offload_managed, offload_closed, offload_stopping;
    int offload_error;
    void *fo, *dev;
};
struct luna_offload_ops { int (*quiesce)(void *, bool); void (*resume)(void *); };
static struct rtl9602c_eth ep = {
    .l34.lock = LOCK_INIT, .offload_retire_lock = LOCK_INIT
};
static struct lock rtl9602c_l34_tc_mutex = LOCK_INIT;
static struct lock bosa_lock = LOCK_INIT;
static bool bosa_held, fsm_running, luna_driver_ready = true;
static unsigned data_suspends;
static unsigned cfg, swctrl, register_writes, flushes, group_flushes, schedules, cases;
static unsigned fail_flush, fail_groups;
static bool fail_after, drop_disable, drop_enable, fail_reset;

static void lock_take(struct lock *l)
{
#ifndef HG1_OFFLOAD_MIPS
    assert(!pthread_mutex_lock(&l->value));
#else
    assert(!l->held); l->held = true;
#endif
}
static void lock_drop(struct lock *l)
{
#ifndef HG1_OFFLOAD_MIPS
    assert(!pthread_mutex_unlock(&l->value));
#else
    assert(l->held); l->held = false;
#endif
}
static void mutex_lock(struct lock *l)
{
    assert(!spin_depth);
#ifndef HG1_OFFLOAD_MIPS
    if (l == &rtl9602c_l34_tc_mutex && pause_at_install)
        (void)pthread_barrier_wait(&install_barrier);
#endif
    lock_take(l);
    if (l == &ep.l34.lock) table_depth++;
    if (l == &bosa_lock) { assert(!bosa_held); bosa_held = true; }
}
static void mutex_unlock(struct lock *l)
{
    if (l == &ep.l34.lock) { assert(table_depth); table_depth--; }
    if (l == &bosa_lock) { assert(bosa_held); bosa_held = false; }
    lock_drop(l);
}
#define spin_lock_irqsave(l, flags) do { (flags) = 0; lock_take(l); spin_depth++; } while (0)
#define spin_unlock_irqrestore(l, flags) do { (void)(flags); assert(spin_depth); spin_depth--; lock_drop(l); } while (0)

static void schedule_work(struct work_struct *w)
{
    assert(spin_depth); w->pending = true; schedules++;
}
static void run_work(struct work_struct *w)
{
    unsigned long flags;
    spin_lock_irqsave(&ep.offload_retire_lock, flags);
    bool pending = w->pending;
    w->pending = false;
    spin_unlock_irqrestore(&ep.offload_retire_lock, flags);
    if (pending) w->fn(w);
}
static void flush_work(struct work_struct *w) { assert(!spin_depth); run_work(w); }
static void cancel_work_sync(struct work_struct *w) { assert(!spin_depth); w->pending = false; }
static u32 l34_rd(struct rtl9602c_l34 *l, u32 off)
{
    assert(table_depth && l == &ep.l34);
    if (off == L34_GLB_CFG) return cfg;
    assert(off == L34_SWTCR0); return swctrl;
}
static void l34_wr(struct rtl9602c_l34 *l, u32 off, u32 value)
{
    assert(table_depth && l == &ep.l34); register_writes++;
    if (off == L34_GLB_CFG) {
        if ((value & 1) ? !drop_enable : !drop_disable) cfg = value;
    } else if (off == L34_SWTCR0) swctrl = value;
    else assert(off == L34_CLR);
}
static bool l34_has_owners(struct rtl9602c_l34 *l) { assert(table_depth); return l->owners; }
#define readl_poll_timeout(addr, value, condition, delay, limit) \
    ((value) = 0, fail_reset ? -ETIMEDOUT : ((condition) ? 0 : -ETIMEDOUT))
#include "offload_engine.inc"

static int rtl9602c_ipmc_quiesce(struct rtl9602c_eth *e)
{
    group_flushes++;
    if (!fail_groups || fail_after) e->l34.groups = 0;
    return fail_groups ? -EIO : 0;
}
static int gpon_flow_offload_flush(void *fo)
{
    assert(fo == &ep); flushes++;
    if (!fail_flush || fail_after) ep.l34.owners = 0;
    return fail_flush ? -ETIMEDOUT : 0;
}
#include "hg1_offload_retire.inc"

static struct {
    const struct luna_offload_ops *offload;
    void *cookie;
    bool offload_retry;
} luna_omci = { &rtl9602c_offload_ops, &ep, false };
static void luna_fsm_stop(void) { assert(bosa_held); fsm_running = false; }
static void luna_resume_poll(void) { assert(bosa_held); fsm_running = true; }
static void luna_data_suspend(void) { assert(!fsm_running); data_suspends++; }
#include "offload_reset.inc"

static void reset(void)
{
    assert(!spin_depth && !table_depth && !bosa_held);
    fsm_running = true; data_suspends = 0; luna_omci.offload_retry = false;
    ep.l34.ready = ep.l34.engine_on = ep.l34.provisioned = true;
    ep.l34.inhibited = false;
    ep.l34.owners = 2; ep.l34.groups = 3;
    ep.offload_managed = true;
    ep.offload_closed = ep.offload_stopping = false;
    ep.offload_error = 0;
    ep.fo = &ep;
    ep.offload_retire_work.fn = rtl9602c_offload_retire_work;
    ep.offload_retire_work.pending = false;
    cfg = 0xf00d0101; swctrl = 0xe0000000;
    register_writes = flushes = group_flushes = schedules = 0;
    fail_flush = fail_groups = 0;
    fail_after = drop_disable = drop_enable = fail_reset = false;
}

static void nic_reset(void)
{
    reset();
    assert(!luna_gpon_nic_reset_begin());
    assert(bosa_held && !fsm_running && data_suspends == 1);
    assert(ep.offload_closed && ep.l34.inhibited && !(cfg & 1));
    unsigned before = flushes;
    /* The hardware reset invalidates the earlier acknowledgement. */
    cfg |= 1; ep.l34.engine_on = true;
    luna_gpon_nic_reset_end();
    assert(!bosa_held && fsm_running && ep.offload_closed);
    assert(ep.l34.inhibited && !(cfg & 1) && flushes == before + 1);
    cases++;

    reset();
    assert(!luna_gpon_nic_reset_begin());
    cfg |= 1; ep.l34.engine_on = true; drop_disable = true;
    luna_gpon_nic_reset_end();
    assert(!bosa_held && fsm_running && !ep.offload_closed);
    assert(luna_data_offload_quiesce(false) == -EIO);
    rtl9602c_offload_resume(&ep);
    assert(ep.l34.inhibited && (cfg & 1));
    drop_disable = false;
    run_work(&ep.offload_retire_work);
    assert(!luna_data_offload_quiesce(false) && !(cfg & 1));
    cases++;

    reset(); fail_flush = 1;
    assert(luna_gpon_nic_reset_begin() == -ETIMEDOUT);
    assert(!bosa_held && fsm_running && data_suspends == 1);
    assert(ep.l34.inhibited && !ep.offload_closed && ep.l34.owners == 2);
    fail_flush = 0;
    assert(!luna_gpon_nic_reset_begin());
    luna_gpon_nic_reset_end();
    assert(!bosa_held && ep.offload_closed && !ep.l34.owners);
    cases++;
}

static void lifecycle(void)
{
    reset();
    assert(rtl9602c_offload_ops.quiesce(&ep, false) == -EAGAIN);
    assert(ep.l34.inhibited && !ep.offload_closed && !register_writes);
    rtl9602c_offload_ops.resume(&ep);
    assert(ep.l34.inhibited); /* A pending close cannot be reopened. */
    run_work(&ep.offload_retire_work);
    assert(ep.offload_closed && !ep.l34.engine_on && !ep.l34.provisioned);
    assert(!ep.l34.owners && !ep.l34.groups && cfg == 0xf00d0100);
    unsigned before = schedules;
    assert(!rtl9602c_offload_ops.quiesce(&ep, false) && schedules == before);
    rtl9602c_offload_ops.resume(&ep);
    assert(!ep.l34.inhibited && !ep.offload_closed && !(cfg & 1));
    ep.l34.owners = 5;
    assert(!rtl9602c_offload_ops.quiesce(&ep, true));
    assert(ep.offload_closed && !ep.l34.owners);
    cases++;

    reset(); ep.l34.inhibited = true; ep.offload_error = -EAGAIN;
    rtl9602c_offload_resume(&ep);
    assert(ep.l34.inhibited && ep.offload_retire_work.pending);
    run_work(&ep.offload_retire_work); rtl9602c_offload_resume(&ep);
    assert(!ep.l34.inhibited && !ep.l34.owners); cases++;

    reset(); ep.l34.ready = false; ep.l34.inhibited = true;
    assert(!rtl9602c_offload_quiesce(&ep, true));
    assert(ep.offload_closed && !register_writes && !flushes && !group_flushes); cases++;

    reset(); ep.offload_managed = false;
    assert(!rtl9602c_offload_quiesce(&ep, true));
    rtl9602c_offload_resume(&ep);
    assert(!ep.l34.inhibited && !register_writes && !schedules); cases++;

    reset(); rtl9602c_offload_retire_stop(&ep);
    assert(ep.offload_stopping && ep.offload_closed && ep.l34.inhibited);
    assert(rtl9602c_offload_quiesce(&ep, false) == -ENODEV);
    rtl9602c_offload_resume(&ep); assert(ep.l34.inhibited);
    assert(!ep.offload_retire_work.pending); cases++;
}

static void faults(void)
{
    for (unsigned stage = 0; stage < 3; stage++) for (unsigned after = 0; after < 2; after++) {
        reset(); fail_after = after;
        if (stage == 0) fail_groups = 1;
        if (stage == 1) fail_flush = 1;
        if (stage == 2) drop_disable = true;
        int rc = rtl9602c_offload_quiesce(&ep, true);
        assert(rc == (stage == 1 ? -ETIMEDOUT : -EIO));
        assert(!ep.offload_closed && ep.l34.inhibited);
        if (stage != 2) assert(!(cfg & 1) && !ep.l34.engine_on);
        for (unsigned retry = 0; retry < 3; retry++) {
            rtl9602c_offload_resume(&ep);
            assert(ep.l34.inhibited);
            assert(rtl9602c_offload_quiesce(&ep, true) == rc);
        }
        fail_groups = fail_flush = 0; drop_disable = false;
        assert(!rtl9602c_offload_quiesce(&ep, true));
        assert(ep.offload_closed && !ep.l34.owners && !ep.l34.groups && !(cfg & 1));
        cases++;
    }
    reset(); ep.l34.inhibited = true;
    mutex_lock(&ep.l34.lock);
    unsigned before = register_writes;
    assert(l34_engine_on(&ep.l34) == -EAGAIN && register_writes == before);
    mutex_unlock(&ep.l34.lock);
    assert(rtl9602c_l34_quiesce(&ep.l34) == -EBUSY);
    assert(!ep.l34.engine_on && ep.l34.owners == 2 && !(cfg & 1));
    ep.l34.owners = 0;
    assert(!rtl9602c_l34_quiesce(&ep.l34));
    ep.l34.inhibited = false;
    mutex_lock(&ep.l34.lock);
    drop_enable = true;
    assert(l34_engine_on(&ep.l34) == -EIO && !ep.l34.engine_on);
    drop_enable = false; fail_reset = true;
    assert(l34_engine_on(&ep.l34) == -ETIMEDOUT && !ep.l34.engine_on);
    fail_reset = false;
    assert(!l34_engine_on(&ep.l34) && ep.l34.engine_on && (cfg & 1));
    mutex_unlock(&ep.l34.lock); cases++;
}

#ifndef HG1_OFFLOAD_MIPS
static void *worker_thread(void *unused)
{
    (void)unused; run_work(&ep.offload_retire_work); return NULL;
}
static void install_interleaving(void)
{
    reset();
    mutex_lock(&rtl9602c_l34_tc_mutex);
    assert(!pthread_barrier_init(&install_barrier, NULL, 2));
    assert(rtl9602c_offload_quiesce(&ep, false) == -EAGAIN);
    pause_at_install = true;
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, worker_thread, NULL));
    (void)pthread_barrier_wait(&install_barrier);
    /* The already-running install finishes before the worker can flush it. */
    assert(!ep.offload_closed && ep.l34.inhibited && !flushes);
    ep.l34.owners = 7;
    mutex_unlock(&rtl9602c_l34_tc_mutex);
    assert(!pthread_join(thread, NULL));
    pause_at_install = false;
    assert(!pthread_barrier_destroy(&install_barrier));
    assert(ep.offload_closed && !ep.l34.owners && !(cfg & 1));
    cases++;
}
#endif
int main(void)
{
    lifecycle(); faults(); nic_reset();
#ifndef HG1_OFFLOAD_MIPS
    install_interleaving();
    printf("Offload retirement: %u lifecycle, fault and concurrency scenarios passed\n", cases);
#else
    puts("Offload retirement: MIPS lifecycle and fault scenarios passed");
#endif
    return 0;
}
