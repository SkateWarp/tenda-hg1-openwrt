// SPDX-License-Identifier: GPL-2.0-or-later
/* Userspace boundary for the actual misc-device handlers. No MMIO or ONU I/O. */
#ifndef HG1_MIB_DEVICE_FIXTURE_H
#define HG1_MIB_DEVICE_FIXTURE_H
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include "gpon_omci_me.h"
#include "gpon_omci_mib.h"
#ifndef __mips__
#include <pthread.h>
#include <stdlib.h>
#include <sys/types.h>
#endif

#define __user
#define __init
#define GFP_KERNEL 0
#define CAP_NET_ADMIN 12
#define THIS_MODULE NULL
#define MISC_DYNAMIC_MINOR 255
#undef static_assert
#define static_assert(x) _Static_assert((x), #x)
static unsigned checks, allocations, live_allocations, fail_allocation;
static bool cap_admin = true, fail_copy_in, fail_copy_out;
#ifdef __mips__
typedef long long loff_t;
struct mutex { bool held; };
static bool luna_omci_lock, in_spin;
static void mutex_init(struct mutex *m) { m->held = false; }
static void mutex_lock(struct mutex *m) { assert(!m->held); m->held = true; }
static void mutex_unlock(struct mutex *m) { assert(m->held); m->held = false; }
static void mutex_destroy(struct mutex *m) { assert(!m->held); }
#define spin_lock_irqsave(lock, flags) do { (flags)=0; assert(!*(lock)); *(lock)=true; in_spin=true; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); assert(*(lock)); in_spin=false; *(lock)=false; } while (0)
static union { u64 align; u8 bytes[32768]; } arena[12];
static bool arena_used[12];
static void *fixture_alloc(size_t n, bool zero)
{
    assert(!in_spin); allocations++;
    if (fail_allocation == allocations) return NULL;
    assert(n <= sizeof(arena[0].bytes));
    for (unsigned i=0;i<12;i++) if(!arena_used[i]) {
        arena_used[i]=true;live_allocations++;
        memset(arena[i].bytes,zero?0:0xa5,n);return arena[i].bytes;
    }
    assert(0);return NULL;
}
static void fixture_free(void *p)
{
    assert(!in_spin);if(!p)return;
    for(unsigned i=0;i<12;i++)if(p==arena[i].bytes) {
        assert(arena_used[i]);arena_used[i]=false;live_allocations--;return;
    }
    assert(0);
}
#define CHECK(x) do { checks++; assert(x); } while (0)
#else
struct mutex { pthread_mutex_t native; };
static pthread_mutex_t luna_omci_lock = PTHREAD_MUTEX_INITIALIZER;
static __thread bool in_spin;
static void mutex_init(struct mutex *m) { assert(!pthread_mutex_init(&m->native,NULL)); }
static void mutex_lock(struct mutex *m) { assert(!pthread_mutex_lock(&m->native)); }
static void mutex_unlock(struct mutex *m) { assert(!pthread_mutex_unlock(&m->native)); }
static void mutex_destroy(struct mutex *m) { assert(!pthread_mutex_destroy(&m->native)); }
#define spin_lock_irqsave(lock, flags) do { (flags)=0; assert(!pthread_mutex_lock(lock)); in_spin=true; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); assert(in_spin); in_spin=false; assert(!pthread_mutex_unlock(lock)); } while (0)
static void *fixture_alloc(size_t n, bool zero)
{
    assert(!in_spin);
    unsigned call=__sync_add_and_fetch(&allocations,1);
    if(fail_allocation==call)return NULL;
    void *p=malloc(n);assert(p);memset(p,zero?0:0xa5,n);
    __sync_add_and_fetch(&live_allocations,1);return p;
}
static void fixture_free(void *p)
{
    assert(!in_spin);if(!p)return;
    free(p);__sync_sub_and_fetch(&live_allocations,1);
}
#define CHECK(x) do { __sync_add_and_fetch(&checks,1); assert(x); } while (0)
#endif
#define kzalloc(n, flags) fixture_alloc((n),true)
#define kvmalloc(n, flags) fixture_alloc((n),false)
#define kvfree(p) fixture_free(p)
#define kfree(p) fixture_free(p)
static struct mutex *copy_out_mutex;
static size_t copy_from_user(void *dst,const void *src,size_t n)
{
    assert(!in_spin);
    if(fail_copy_in || !src) {fail_copy_in=false;return n;}
    memcpy(dst,src,n);return 0;
}
static size_t copy_to_user(void *dst,const void *src,size_t n)
{
    assert(!in_spin);
    if(copy_out_mutex) {
#ifdef __mips__
        CHECK(copy_out_mutex->held);
#else
        int rc=pthread_mutex_trylock(&copy_out_mutex->native);
        if(!rc)pthread_mutex_unlock(&copy_out_mutex->native);
        CHECK(rc==EBUSY);
#endif
    }
    if(fail_copy_out || !dst) {fail_copy_out=false;return n;}
    memcpy(dst,src,n);return 0;
}
static bool capable(int capability) { assert(capability==CAP_NET_ADMIN);return cap_admin; }
struct inode { int unused; };
struct file { void *private_data; };
struct file_operations {
    void *owner;
    int (*open)(struct inode*,struct file*);
    int (*release)(struct inode*,struct file*);
    ssize_t (*write)(struct file*,const char*,size_t,loff_t*);
    long (*unlocked_ioctl)(struct file*,unsigned int,unsigned long);
};
struct miscdevice { int minor; const char *name; int mode; const struct file_operations *fops; };
static int misc_register(struct miscdevice *d) { assert(d->mode==0600);return 0; }
static void misc_deregister(struct miscdevice *d) { assert(d->mode==0600); }
#define pr_warn(...) ((void)0)
static struct { struct omci_onu *onu; } luna_omci;
static u32 luna_mib_incarnation = 1;
static struct gpon_mib_profile *luna_mib_profile;
#ifdef __mips__
static struct mutex bosa_lock, luna_fsm_lock;
#else
static struct mutex bosa_lock = { PTHREAD_MUTEX_INITIALIZER };
static struct mutex luna_fsm_lock = { PTHREAD_MUTEX_INITIALIZER };
#endif
#define spin_lock_bh(lock) mutex_lock(lock)
#define spin_unlock_bh(lock) mutex_unlock(lock)
static bool luna_lease_read(void *out) { (void)out; return false; }
static int luna_data_offload_quiesce(bool wait) { (void)wait; return 0; }
#include "luna_omci_mib.inc"

static struct omci_onu fixture_onu;
static union {
    struct gpon_mib_profile profile;
    u8 bytes[sizeof(struct gpon_mib_profile)+GPON_MIB_MAX_DATA];
} fixture_input;
static struct file fixture_open_file(void)
{
    struct file file={0};CHECK(luna_mib_open(NULL,&file)==0);return file;
}
static void fixture_close_file(struct file *file)
{
    CHECK(luna_mib_release(NULL,file)==0);file->private_data=NULL;
}
static long fixture_ioctl(struct file *file,unsigned int command,void *arg)
{
    return luna_mib_ioctl(file,command,(unsigned long)(uintptr_t)arg);
}
static void fixture_start(void)
{
    CHECK(!live_allocations);fail_allocation=0;fail_copy_in=fail_copy_out=false;cap_admin=true;
    omci_onu_init(&fixture_onu,(const u8*)"TEST0000",0);
    luna_omci.onu=&fixture_onu;
    luna_mib_incarnation=omci_mib_generation_next(luna_mib_incarnation);
    const u8 association[]={10,OMCI_VEIP_INST>>8,OMCI_VEIP_INST&0xff};
    CHECK(omci_store_create(&fixture_onu,171,1,association,sizeof(association)));
    CHECK(omci_store_put(&fixture_onu,309,3,NULL,0));
    CHECK(omci_store_put(&fixture_onu,24,7,NULL,0));
    const u8 opaque[]={0x31,0x24,0xff,0x87};
    CHECK(omci_store_put(&fixture_onu,2000,9,opaque,sizeof(opaque)));
    memset(&fixture_input,0,sizeof(fixture_input));
    struct gpon_mib_profile *p=&fixture_input.profile;
    p->version=GPON_MIB_ABI_VERSION;p->count=2;p->data_size=GPON_MIB_MAX_DATA;
    p->rules[0]=(struct gpon_mib_rule){.class_id=4048,.instance=7,.action=GPON_MIB_PRESENT};
    p->rules[1]=(struct gpon_mib_rule){.class_id=4048,.instance=7,.attribute=4,
        .action=GPON_MIB_TABLE,.length=GPON_MIB_MAX_DATA};
    for(unsigned i=0;i<GPON_MIB_MAX_DATA;i++)p->data[i]=(u8)(i^(i>>8)^0x51);
    struct file file=fixture_open_file();
    CHECK(luna_mib_write(&file,(const char*)p,sizeof(*p)+p->data_size,NULL)==(long)(sizeof(*p)+p->data_size));
    fixture_close_file(&file);
}
static void fixture_finish(void)
{
    luna_mib_exit();luna_omci.onu=NULL;CHECK(!live_allocations);
}
static u32 fixture_bind(struct file *file,u16 cls)
{
    struct gpon_mib_dump view={.class_filter=cls,.count=GPON_MIB_DUMP_BATCH};
    CHECK(!fixture_ioctl(file,GPON_MIB_DUMP,&view));CHECK(view.epoch);return view.epoch;
}
#endif
