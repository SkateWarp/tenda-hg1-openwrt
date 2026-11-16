/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Actual loop start/shutdown; modeled workqueue admission and switch register. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
static unsigned checks,cases;
#define CHECK(x) do { checks++; assert(x); } while(0)
#define EXPORT_SYMBOL_GPL(x)
#define READ_ONCE(x) (x)
#define BIT(n) (1u<<(n))
#define max(a,b) ((a)>(b)?(a):(b))
#define HZ 100
#define LAN_LOOP_ETHERTYPE 0x88b5
#define RLDP_ETHERTYPE 0x8899
#define RLDP_CTRL 1
#define netdev_err(...) ((void)0)
#define netdev_info(...) ((void)0)
struct mutex { bool held; };
struct delayed_work { bool initialized,pending,disabled; };
struct luna_loop_ops { void *xmit; };
struct luna_loop {
    struct mutex lifecycle_lock;
    bool stopping,engine;
    struct delayed_work work;
    struct luna_loop_ops *ops;
    unsigned char id[6];
    void *ndev;
};
static unsigned loop_probe_s=2,loop_ethertype;
static unsigned arms,disables,engine_stops,queue_attempts,random_calls;
static bool arm_error,engine_running;
static void mutex_lock(struct mutex *m) { CHECK(!m->held);m->held=true; }
static void mutex_unlock(struct mutex *m) { CHECK(m->held);m->held=false; }
static void get_random_bytes(void *p,size_t n) { memset(p,0xa5,n);random_calls++; }
static int loop_engine_arm(struct luna_loop *l)
{
    CHECK(l->lifecycle_lock.held && !l->stopping);arms++;
    engine_running=!arm_error;return arm_error?-1:0;
}
static unsigned loop_lan_mask(struct luna_loop *l) { return 1; }
static bool schedule_delayed_work(struct delayed_work *w,unsigned when)
{
    CHECK(w->initialized);queue_attempts++;
    if (w->disabled) return false;
    w->pending=true;return true;
}
static void disable_delayed_work_sync(struct delayed_work *w)
{
    CHECK(w->initialized && !w->disabled);w->disabled=true;w->pending=false;disables++;
}
static int loop_set(struct luna_loop *l,u32 r,u32 mask,u32 val)
{
    CHECK(l->lifecycle_lock.held && l->stopping && !l->work.pending);
    CHECK(r==RLDP_CTRL && mask==BIT(0) && !val);engine_running=false;engine_stops++;return 0;
}
#include "production_loop_shutdown.inc"

static void print_count(unsigned n)
{ char b[16];unsigned i=15;b[i]=0;do { b[--i]='0'+n%10;n/=10; } while(n);puts(b+i); }
int main(void)
{
    luna_loop_shutdown(NULL);luna_loop_start(NULL);
    for (unsigned engine=0;engine<2;engine++) for (unsigned started=0;started<2;started++)
        for (unsigned fail=0;fail<2;fail++) {
            cases++;struct luna_loop_ops ops={.xmit=(void *)1};
            struct luna_loop l={.engine=engine,.ops=&ops,.work={.initialized=true}};
            arms=disables=engine_stops=queue_attempts=random_calls=0;
            arm_error=fail;engine_running=false;
            if (started) luna_loop_start(&l);
            CHECK(arms==engine*started);
            CHECK(l.work.pending==(bool)(started && (!engine || !fail)));
            luna_loop_shutdown(&l);
            CHECK(l.stopping && l.work.disabled && !l.work.pending);
            CHECK(disables==1 && engine_stops==engine && !engine_running);
            unsigned previous_arms=arms,previous_random=random_calls;
            for (unsigned i=0;i<8;i++) { luna_loop_shutdown(&l);luna_loop_start(&l); }
            CHECK(disables==1 && arms==previous_arms && random_calls==previous_random);
            /* A late RX or completed worker cannot enqueue disabled work. */
            CHECK(!schedule_delayed_work(&l.work,0) && !l.work.pending);
        }
    puts("loop_shutdown assertions / scenarios:");print_count(checks);print_count(cases);
    return 0;
}
