/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Actual production lifecycle; GPIO, IRQ, workqueue and constructor boundaries.
 * This is not an ASIC, kernel scheduler or complete hardware-init emulator. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#ifndef HG1_SHUTDOWN_MIPS
#include <pthread.h>
#include <unistd.h>
#endif

static unsigned checks, cases;
#define CHECK(x) do { checks++; assert(x); } while (0)
#define __init
#define EXPORT_SYMBOL(x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define WARN_ON_ONCE(x) (x)
#define pr_info(...) ((void)0)
#define BIT(x) (1u<<(x))
typedef unsigned umode_t;
struct seq_file { int unused; };
struct mutex {
#ifndef HG1_SHUTDOWN_MIPS
    pthread_mutex_t raw;
#endif
    bool held;
};
#ifdef HG1_SHUTDOWN_MIPS
#define DEFINE_MUTEX(x) struct mutex x
#else
#define DEFINE_MUTEX(x) struct mutex x={.raw=PTHREAD_MUTEX_INITIALIZER}
#endif
static void mutex_lock(struct mutex *m)
{
#ifndef HG1_SHUTDOWN_MIPS
    assert(!pthread_mutex_lock(&m->raw));
#endif
    CHECK(!m->held); m->held=true;
}
static void mutex_unlock(struct mutex *m)
{
    CHECK(m->held); m->held=false;
#ifndef HG1_SHUTDOWN_MIPS
    assert(!pthread_mutex_unlock(&m->raw));
#endif
}
#define lockdep_assert_held(m) CHECK((m)->held)
static DEFINE_MUTEX(bosa_lock);
struct work_struct { bool initialized, pending, disabled; };
struct timer_list { bool initialized, active, dead; };
struct proc_dir_entry { bool owned; };
struct notifier_block { int (*notifier_call)(struct notifier_block *,unsigned long,void *); };
#define SYS_RESTART 1
#define SYS_HALT 2
#define SYS_POWER_OFF 3
#define NOTIFY_DONE 0
#define SW_INTR_IMR 1
#define GPON_INTR_MASK 2
static bool luna_stopping, luna_driver_ready, luna_hg1=true;
static bool luna_gpon_irq_requested, luna_gpon_irq_parked;
static int luna_gpon_irq, bosa_laser_up;
static void *gpon_base, *swcore_base, *ponip_base;
static void *laser_tx_dis, *laser_tx_pwr;
static struct timer_list gpon_fsm_timer;
static struct work_struct gpon_cdr_reset_work, luna_ds_ploam_work, luna_omci_work;
static struct work_struct gpon_optical_work, luna_uni_apply_work, o5loss_work;
static struct proc_dir_entry *luna_health_proc;
#ifdef CONFIG_LUNA_HG1_OPTICS
static struct proc_dir_entry *hg1_optics_proc;
#endif
static struct proc_dir_entry nodes[32];
static unsigned node_next, node_removed, create_fail, node_attempts;
static unsigned stops, quiesces, uni_closes, timer_stops, irq_disables, irq_frees;
static unsigned unmaps, gpio_holds, close_upstream, unregisters, huawei_cancels;
static unsigned sequence, inhibit_at, mask_at, disable_at, ds_cancel_at, free_at;
static int stop_error, quiesce_error, register_error, constructor_stage;
static bool registered, concurrent;
static struct proc_dir_entry *proc_create_single(const char *n,umode_t m,void *parent,
                                                int (*show)(struct seq_file *,void *))
{
    node_attempts++;
    if (create_fail && node_attempts==create_fail) return NULL;
    CHECK(node_next<ARRAY_SIZE(nodes));
    nodes[node_next].owned=true;return &nodes[node_next++];
}
static const struct proc_ops { unsigned int unused; } luna_owner_ops;
static struct proc_dir_entry *proc_create(const char *name, umode_t mode, void *parent,
                                          const struct proc_ops *ops)
{
    CHECK(mode == 0600 && !parent && ops == &luna_owner_ops);
    return proc_create_single(name, mode, parent, NULL);
}
static void proc_remove(struct proc_dir_entry *p)
{
    if (!p) return;
    CHECK(p->owned);p->owned=false;node_removed++;
}
static int hg1_optics_stop_locked(int why)
{
    CHECK(bosa_lock.held && luna_stopping);stops++;inhibit_at=++sequence;
#ifndef HG1_SHUTDOWN_MIPS
    if (concurrent) usleep(20000);
#endif
    return stop_error;
}
static int luna_quiesce_locked(void)
{
    CHECK(bosa_lock.held && luna_stopping);quiesces++;
    if (!inhibit_at) inhibit_at=++sequence;
    return quiesce_error;
}
static unsigned luna_omci_lock;
static bool luna_uni_closing;
#define spin_lock_irqsave(p,f) do { (f)=0; CHECK(bosa_lock.held && !luna_omci_lock);luna_omci_lock=1; } while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(f);CHECK(luna_omci_lock==1);luna_omci_lock=0;uni_closes++; } while(0)
static void timer_shutdown_sync(struct timer_list *t)
{
    CHECK(t->initialized && !bosa_lock.held);CHECK(inhibit_at);
    t->active=false;t->dead=true;timer_stops++;
}
static void cancel_work_sync(struct work_struct *w)
{
    CHECK(w->initialized && !bosa_lock.held);w->pending=false;
    if (w==&luna_ds_ploam_work) { CHECK(disable_at);ds_cancel_at=++sequence; }
}
static void cancel_delayed_work_sync(struct work_struct *w) { cancel_work_sync(w); }
static void disable_work_sync(struct work_struct *w)
{ cancel_work_sync(w);w->disabled=true; }
static void disable_delayed_work_sync(struct work_struct *w) { disable_work_sync(w); }
static bool queue_after_stop(struct work_struct *w)
{ if (w->disabled) return false;w->pending=true;return true; }
static void sw_field(unsigned r,unsigned a,unsigned b,unsigned v)
{
    CHECK(r==SW_INTR_IMR && a==10 && b==10 && !v && gpon_fsm_timer.dead);
    mask_at=++sequence;
}
static void gpon_wr(unsigned r,unsigned v) { CHECK(r==GPON_INTR_MASK && !v && mask_at); }
static void disable_irq(int irq)
{
    CHECK(irq==luna_gpon_irq && luna_gpon_irq_requested && mask_at);
    CHECK(!irq_disables);irq_disables++;disable_at=++sequence;
}
static void free_irq(int irq,void *cookie)
{
    CHECK(irq==luna_gpon_irq && !cookie && ds_cancel_at>disable_at);
    CHECK(!irq_frees);irq_frees++;free_at=++sequence;
}
static void hg1_huawei_shutdown(void) { CHECK(!bosa_lock.held);huawei_cancels++; }
static int register_reboot_notifier(struct notifier_block *n)
{
    CHECK(!registered);if (register_error) return register_error;
    registered=true;return 0;
}
static void unregister_reboot_notifier(struct notifier_block *n);
static void gpon_led_sysfs_exit(void) {}
static void luna_mib_exit(void) {}
static void luna_mon_unregister(void) {}
static void luna_dis_unregister(void) { CHECK(!bosa_lock.held); }
static void iounmap(void *p)
{
    CHECK(p);for (unsigned i=0;i<node_next;i++) CHECK(!nodes[i].owned);
    unmaps++;
}
static void luna_laser_gpio_put(void) { laser_tx_dis=laser_tx_pwr=NULL; }
static int luna_gpio_drive(void *p,bool value,const char *why)
{
    CHECK(bosa_lock.held && value);if (p) gpio_holds++;return 0;
}
static void luna_close_upstream(void)
{
    CHECK(bosa_lock.held && gpon_base && swcore_base && ponip_base);close_upstream++;
}

#include "production_gpon_shutdown.inc"

static void unregister_reboot_notifier(struct notifier_block *n)
{
    CHECK(!luna_shutdown_lock.held && registered);registered=false;unregisters++;
}
/* Explicit constructor boundary: the actual hardware constructor is inspected
 * for registration/async publication placement during source review. */
static int rtl9602c_gpon_construct(void)
{
    CHECK(luna_shutdown_lock.held);
    if (!constructor_stage) return -ENODEV;
    gpon_base=(void *)1;
    if (constructor_stage==1) return -ENOMEM;
    swcore_base=(void *)2;ponip_base=(void *)3;
    laser_tx_dis=(void *)4;laser_tx_pwr=(void *)5;
    int ret=luna_shutdown_register();
    if (ret) return ret;
    CHECK(registered);
    for (unsigned i=0;i<3;i++) luna_status_create("owned",0400,NULL);
    if (constructor_stage==3) return -EINVAL;
    struct work_struct *w[]={&gpon_cdr_reset_work,&luna_ds_ploam_work,&luna_omci_work,
        &gpon_optical_work,&luna_uni_apply_work,&o5loss_work};
    for (unsigned i=0;i<ARRAY_SIZE(w);i++) w[i]->initialized=w[i]->pending=true;
    gpon_fsm_timer.initialized=gpon_fsm_timer.active=true;
    luna_async_initialized=luna_driver_ready=true;bosa_laser_up=1;
    luna_gpon_irq=7;
    luna_gpon_irq_requested=constructor_stage!=5;
    luna_gpon_irq_parked=luna_gpon_irq_requested;
    return 0;
}
static void reset_case(void)
{
    cases++;CHECK(!bosa_lock.held && !luna_shutdown_lock.held);
    luna_shutdown_registered=luna_async_initialized=luna_shutdown_done=false;
    luna_shutdown_error=0;luna_status_node_count=0;
    luna_stopping=luna_driver_ready=false;luna_hg1=true;bosa_laser_up=0;
    luna_gpon_irq_requested=luna_gpon_irq_parked=false;luna_gpon_irq=0;
    gpon_base=swcore_base=ponip_base=laser_tx_dis=laser_tx_pwr=NULL;
    memset(&gpon_fsm_timer,0,sizeof(gpon_fsm_timer));
    struct work_struct *w[]={&gpon_cdr_reset_work,&luna_ds_ploam_work,&luna_omci_work,
        &gpon_optical_work,&luna_uni_apply_work,&o5loss_work};
    for (unsigned i=0;i<ARRAY_SIZE(w);i++) memset(w[i],0,sizeof(*w[i]));
    memset(nodes,0,sizeof(nodes));memset(luna_status_nodes,0,sizeof(luna_status_nodes));
    node_next=node_removed=create_fail=node_attempts=0;
    stops=quiesces=uni_closes=timer_stops=irq_disables=irq_frees=0;
    unmaps=gpio_holds=close_upstream=unregisters=huawei_cancels=0;
    sequence=inhibit_at=mask_at=disable_at=ds_cancel_at=free_at=0;
    stop_error=quiesce_error=register_error=constructor_stage=0;
    registered=concurrent=false;luna_omci_lock=0;luna_uni_closing=false;
}
#ifndef HG1_SHUTDOWN_MIPS
static pthread_barrier_t start_barrier;
static int results[8];
static void *shutdown_thread(void *arg)
{
    pthread_barrier_wait(&start_barrier);
    results[(uintptr_t)arg]=luna_gpon_shutdown();return NULL;
}
#endif
static void print_count(unsigned n)
{ char b[16];unsigned i=15;b[i]=0;do { b[--i]='0'+n%10;n/=10; } while(n);puts(b+i); }
int main(void)
{
    for (int stage=0;stage<4;stage++) {
        reset_case();constructor_stage=stage;
        if (stage==2) register_error=-EIO;
        CHECK(rtl9602c_gpon_init()<0);
        CHECK(!luna_async_initialized && !luna_stopping && !luna_shutdown_done);
        CHECK(!timer_stops && !irq_disables && !irq_frees && !registered);
        CHECK(unmaps==(stage==0?0:stage==1?1:3));
        CHECK(node_removed==(stage==3?3:0));
        CHECK(unregisters==(stage==3));
        CHECK(gpio_holds==(stage>=2?2:0));
        CHECK(!luna_gpon_shutdown() && luna_shutdown_done && luna_stopping);
        CHECK(!timer_stops && !irq_disables && !irq_frees && !registered);
        CHECK(luna_uni_closing && uni_closes==1 && !luna_omci_lock);
        CHECK(!luna_gpon_shutdown() && uni_closes==1);
    }
    for (unsigned f=0;f<4;f++) {
        reset_case();constructor_stage=4;CHECK(!rtl9602c_gpon_init());
        stop_error=f&1?-EIO:0;quiesce_error=f&2?-ETIMEDOUT:0;
#ifdef CONFIG_LUNA_HG1_OPTICS
        int expected=stop_error?:quiesce_error;
#else
        int expected=quiesce_error;
#endif
        CHECK(luna_gpon_shutdown()==expected);
        CHECK(luna_stopping && luna_shutdown_done && !luna_driver_ready);
        CHECK(!bosa_laser_up && gpon_fsm_timer.dead && !gpon_fsm_timer.active);
        CHECK(timer_stops==1 && irq_disables==1 && irq_frees==1);
        CHECK(inhibit_at<mask_at && mask_at<disable_at && ds_cancel_at<free_at);
        CHECK(quiesces==1 && uni_closes==1);
        struct work_struct *closed[]={&gpon_cdr_reset_work,&luna_omci_work,
            &gpon_optical_work,&luna_uni_apply_work,&o5loss_work};
        for (unsigned i=0;i<ARRAY_SIZE(closed);i++)
            CHECK(!queue_after_stop(closed[i]) && !closed[i]->pending);
        for (unsigned i=0;i<8;i++) CHECK(luna_gpon_shutdown()==expected);
        CHECK(timer_stops==1 && irq_frees==1 && quiesces==1);
        luna_shutdown_unregister();mutex_lock(&luna_shutdown_lock);
        luna_release_locked();mutex_unlock(&luna_shutdown_lock);
        CHECK(unmaps==3 && node_removed==3 && !registered);
    }
    reset_case();constructor_stage=5;CHECK(!rtl9602c_gpon_init());
    CHECK(!luna_gpon_shutdown());CHECK(!irq_disables && !irq_frees && !mask_at);
    CHECK(luna_gpon_irq==7); /* vector alone is deliberately not ownership */
    reset_case();constructor_stage=4;CHECK(!rtl9602c_gpon_init());
    CHECK(luna_shutdown_notify(NULL,99,NULL)==NOTIFY_DONE && !luna_stopping);
    CHECK(luna_shutdown_notify(NULL,SYS_HALT,NULL)==NOTIFY_DONE && luna_stopping);
    CHECK(luna_shutdown_notify(NULL,SYS_POWER_OFF,NULL)==NOTIFY_DONE && irq_frees==1);
    reset_case();create_fail=2;
    luna_owner_query_create();
    luna_owner_query_create(); /* injected partial registration failure */
    for (unsigned i=0;i<20;i++) luna_status_create("test",0400,NULL);
    CHECK(luna_status_node_count==17 && node_next==17 && node_attempts==18);
    luna_status_remove();CHECK(node_removed==17 && !luna_status_node_count);
    luna_status_remove();CHECK(node_removed==17);
#ifndef HG1_SHUTDOWN_MIPS
    reset_case();constructor_stage=4;CHECK(!rtl9602c_gpon_init());concurrent=true;
    pthread_t threads[8];CHECK(!pthread_barrier_init(&start_barrier,NULL,8));
    for (uintptr_t i=0;i<8;i++) CHECK(!pthread_create(&threads[i],NULL,shutdown_thread,(void *)i));
    for (unsigned i=0;i<8;i++) CHECK(!pthread_join(threads[i],NULL));
    for (unsigned i=0;i<8;i++) CHECK(!results[i]);
    CHECK(quiesces==1 && timer_stops==1 && irq_frees==1);
    CHECK(!pthread_barrier_destroy(&start_barrier));
#endif
    puts("gpon_shutdown assertions / scenarios:");print_count(checks);print_count(cases);
    return 0;
}
