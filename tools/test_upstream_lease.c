/* SPDX-License-Identifier: GPL-2.0-only */
#define main ownership_fixtures
#include "test_routed_upstream_owner.c"
#undef main
#include "luna_upstream_lease.h"

static bool luna_stopping, luna_nic_reset_pending;
#ifndef __mips__
#include <pthread.h>
#include <sched.h>
#define DEFINE_SPINLOCK(n) pthread_mutex_t n = PTHREAD_MUTEX_INITIALIZER
#define LOCK(x) assert(!pthread_mutex_lock(x))
#define UNLOCK(x) assert(!pthread_mutex_unlock(x))
#else
#define DEFINE_SPINLOCK(n) bool n
#define LOCK(x) do {assert(!*(x)); *(x)=true;} while (0)
#define UNLOCK(x) do {assert(*(x)); *(x)=false;} while (0)
#endif
#define spin_lock_irqsave(x, f) do { (f)=0; LOCK(x); } while (0)
#define spin_unlock_irqrestore(x, f) do { (void)(f); UNLOCK(x); } while (0)
#define spin_lock_bh(x) LOCK(x)
#define spin_unlock_bh(x) UNLOCK(x)
#define mutex_lock(x) LOCK(x)
#define mutex_unlock(x) UNLOCK(x)
#define EXPORT_SYMBOL_GPL(x)
#undef READ_ONCE
#define READ_ONCE(x) __atomic_load_n(&(x),__ATOMIC_RELAXED)
#define WRITE_ONCE(x, v) __atomic_store_n(&(x),(v),__ATOMIC_RELAXED)
static DEFINE_SPINLOCK(bosa_lock);
static DEFINE_SPINLOCK(luna_fsm_lock);
static DEFINE_SPINLOCK(luna_omci_lock);
#include "luna_upstream_lifetime.inc"
static bool luna_activation_ready=true, luna_omci_id_set=true;
static struct omci_identity luna_omci_id;
#define VLAN_VID_MASK 4095
/* Identity text parsing and the existing producer callbacks have their own
 * tests. Exercise the production writer against two known numeric VIDs. */
bool omci_id_set_str(struct omci_identity *id, enum omci_id_field field, const char *text)
{
	assert(field==OMCI_ID_WAN_VLAN);
	if (!strcmp(text,"100")) put(id->wan_vlan,100);
	else if (!strcmp(text,"101")) put(id->wan_vlan,101);
	else return false;
	return true;
}
void omci_id_default(struct omci_identity *id) { memset(id,0,sizeof(*id)); }
static unsigned suspensions;
static void luna_data_suspend(void) { suspensions++; }
#include "lease_glue.inc"
#include "luna_upstream_borrow.inc"

static unsigned calls, applies;
static int guard, wait_result;
static unsigned waited;
static int quiesce(void *cookie, bool wait)
{
	assert(cookie == &guard);
	calls++;
	if (wait) {
		waited++;
		return wait_result;
	}
	return guard;
}
static int target(void *cookie, const struct luna_upstream_lease *s)
{
	assert(cookie == &guard && s->vid && s->version);
	applies++;
	return 0;
}
static int block(void *cookie) { assert(cookie == &guard); return 0; }
static const struct lease_adapter hw = { .quiesce=quiesce, .block_atomic=block };

#ifndef __mips__
/* The revoke must serialize after an already-entered final commit. */
static volatile int entered, started, finished;
static struct luna_upstream_lease held;
static int slow_use(void *cookie, const struct luna_upstream_lease *s)
{
	assert(cookie == &guard && s->version == held.version);
	__atomic_store_n(&entered,1,__ATOMIC_RELEASE);
	while (!__atomic_load_n(&started,__ATOMIC_ACQUIRE)) sched_yield();
	assert(!__atomic_load_n(&finished,__ATOMIC_ACQUIRE));
	return 0;
}
static void *consumer(void *unused)
{
	(void)unused;
	assert(!luna_gpon_upstream_use(&guard,&held,slow_use));
	return NULL;
}
static void *retire(void *unused)
{
	(void)unused;
	while (!__atomic_load_n(&entered,__ATOMIC_ACQUIRE)) sched_yield();
	__atomic_store_n(&started,1,__ATOMIC_RELEASE);
	assert(luna_lease_revoke(&guard) == held.version);
	__atomic_store_n(&finished,1,__ATOMIC_RELEASE);
	return NULL;
}
#endif

int main(void)
{
	struct luna_upstream_lease a,b,other;
	struct omci_vlan_service view = { .vid=200, .gem_port=263, .alloc_known=true, .alloc_id=102 };
	assert(!ownership_fixtures());
	luna_omci.cookie=&guard; luna_omci.offload=&hw;
	assert(luna_gpon_upstream_reserve(&other,200,&other)==-ENODEV);
	assert(!luna_gpon_upstream_reserve(&guard,200,&a));
	assert(a.flow==12 && a.qid==38 && a.gem==263);
	assert(luna_gpon_upstream_reserve(&guard,100,&b)==-EBUSY);
	assert(!luna_gpon_upstream_use(&guard,&a,target));
	assert(luna_gpon_upstream_use(&other,&a,target)==-ESTALE);
	assert(luna_gpon_upstream_release(&other,&a)==-ESTALE);
	other=a; other.qid++;
	assert(luna_gpon_upstream_use(&guard,&other,target)==-ESTALE);
	assert(luna_gpon_upstream_release(&guard,&other)==-ESTALE);
	luna_svc_publish(&view,1);
	assert(!calls && luna_gpon_svc_flow(200)==12);
	/* Same physical GEM persists; only its VID changes. */
	guard=-EAGAIN; view.vid=201; luna_svc_publish(&view,1);
	assert(calls==1 && luna_gpon_svc_flow(200)==12 && !luna_gpon_svc_flow(201));
	assert(luna_gpon_upstream_use(&guard,&a,target)==-ESTALE);
	guard=-EIO; luna_svc_publish(&view,1);
	assert(luna_gpon_svc_flow(200)==12 && !luna_gpon_svc_flow(201));
	guard=0; luna_svc_publish(&view,1);
	assert(!luna_gpon_svc_flow(200) && luna_gpon_svc_flow(201)==12);
	assert(!luna_gpon_upstream_release(&guard,&a));
	luna_omci.offload_retry=false;
	put(onu.store[4].body,201);
	assert(!luna_gpon_upstream_reserve(&guard,201,&b) && b.version>a.version);
	luna_lease_ack(&guard,a.version);
	assert(!luna_gpon_upstream_use(&guard,&b,target));
	assert(luna_gpon_upstream_use(&guard,&a,target)==-ESTALE);
	managed=true; assert(luna_gpon_upstream_use(&guard,&b,target)==-ESTALE); managed=false;
	assert(!luna_gpon_upstream_release(&guard,&b));
	assert(luna_lease_model_write(0x40|OMCI_MT_SET));
	assert(luna_lease_model_write(0x40|OMCI_MT_CREATE));
	assert(luna_lease_model_write(0x40|OMCI_MT_DELETE));
	assert(!luna_lease_model_write(0x40|OMCI_MT_GET));
	assert(!luna_lease_model_write(0x40|OMCI_MT_MIB_UPLOAD));
	assert(luna_lease_model_write(0x1f));
	assert(!luna_gpon_upstream_reserve(&guard,100,&b));
	luna_activation_ready=false; guard=-EIO;
	assert(hg1_wan_vlan_set("101")==-EIO && !suspensions);
	assert(get_unaligned_be16(onu.id.wan_vlan)==100);
	assert(luna_gpon_upstream_use(&guard,&b,target)==-ESTALE);
	luna_activation_ready=true; guard=-EAGAIN; wait_result=-EIO;
	assert(hg1_wan_vlan_set("101")==-EIO && waited==1 && !suspensions);
	assert(get_unaligned_be16(onu.id.wan_vlan)==100);
	wait_result=0;
	assert(!hg1_wan_vlan_set("101") && waited==2 && suspensions==1);
	guard=0;
	assert(get_unaligned_be16(onu.id.wan_vlan)==101);
	assert(!hg1_wan_vlan_set("100") && suspensions==2);
	luna_omci.offload_retry=false;
	assert(!luna_gpon_upstream_reserve(&guard,100,&b));
#ifndef __mips__
	pthread_t c,r; held=b;
	assert(!pthread_create(&c,NULL,consumer,NULL)); assert(!pthread_create(&r,NULL,retire,NULL));
	assert(!pthread_join(c,NULL)); assert(!pthread_join(r,NULL)); assert(finished);
#endif
	luna_lease_detach(&guard);
	assert(luna_gpon_upstream_use(&guard,&b,target)==-ESTALE);
	luna_lease_ack(&guard,b.version);
	assert(luna_gpon_upstream_reserve(&guard,100,&b)==-EOVERFLOW);
	/* New fixture state at the counter boundary, with no current attachment
	 * or prior hardware work. A released maximum token cannot wrap to one. */
	luna_lease.version=~(u64)0-1; luna_lease_retiring=false;
	assert(!luna_gpon_upstream_reserve(&guard,100,&b) && b.version==~(u64)0);
	assert(!luna_gpon_upstream_release(&guard,&b));
	assert(luna_gpon_upstream_reserve(&guard,100,&a)==-EOVERFLOW);
	assert(applies==2);
	puts("leased map, failed cleanup, ABA, wrong owner, OMCI and detach controls passed");
	return 0;
}
