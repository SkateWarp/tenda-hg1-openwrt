// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "mib_device_fixture.h"

static struct gpon_mib_query scalar = {.class_id=256,.attribute=1};
static struct gpon_mib_snapshot snapshot;

static void take(struct file *file,u32 epoch,u16 cls,u16 inst,u8 attr)
{
    snapshot=(struct gpon_mib_snapshot){.class_id=cls,.instance=inst,.attribute=attr,
        .epoch=epoch,.op=GPON_MIB_SNAPSHOT_TAKE};
    CHECK(!fixture_ioctl(file,GPON_MIB_SNAPSHOT,&snapshot));
    CHECK(snapshot.snapshot_id && !snapshot.value_len);
    for(unsigned i=0;i<sizeof(snapshot.value);i++)CHECK(!snapshot.value[i]);
}

static void binding_and_lifetime(void)
{
    fixture_start();
    struct file a=fixture_open_file(),b=fixture_open_file();
    CHECK(!fixture_ioctl(&a,GPON_MIB_QUERY,&scalar));
    CHECK(!scalar.result && scalar.length==4);
    u32 epoch=fixture_bind(&a,256);
    struct gpon_mib_query sw={.class_id=7,.attribute=1};
    CHECK(fixture_ioctl(&a,GPON_MIB_QUERY,&sw)==-EINVAL);
    CHECK(!fixture_ioctl(&b,GPON_MIB_QUERY,&sw));
    CHECK(!sw.result);
    struct gpon_mib_dump again={.count=1};
    CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&again)==-EINVAL);
    again=(struct gpon_mib_dump){.epoch=epoch,.class_filter=7,.count=1};
    CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&again)==-EINVAL);
    omci_onu_reinit(&fixture_onu,(const u8*)"TEST1111",0);
    CHECK(fixture_onu.mib_epoch!=epoch);
    CHECK(fixture_ioctl(&a,GPON_MIB_QUERY,&scalar)==-EAGAIN);
    again=(struct gpon_mib_dump){.epoch=epoch,.class_filter=256,.count=1};
    CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&again)==-EAGAIN);
    CHECK(!fixture_ioctl(&b,GPON_MIB_QUERY,&scalar));
    fixture_close_file(&a);a=fixture_open_file();
    epoch=fixture_bind(&a,0);
    take(&a,epoch,4048,7,4);
    snapshot.op=GPON_MIB_SNAPSHOT_READ;snapshot.length=1;
    luna_omci.onu=NULL;luna_mib_incarnation=omci_mib_generation_next(luna_mib_incarnation);
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-ENODEV);
    luna_omci.onu=&fixture_onu;luna_mib_incarnation=omci_mib_generation_next(luna_mib_incarnation);
    CHECK(fixture_onu.mib_epoch==epoch); /* same address and epoch, new owner */
    CHECK(fixture_ioctl(&a,GPON_MIB_QUERY,&scalar)==-EAGAIN);
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EAGAIN);
    fixture_close_file(&a);fixture_close_file(&b);fixture_finish();
}

static void snapshots_and_bounds(void)
{
    fixture_start();
    struct file a=fixture_open_file(),b=fixture_open_file();
    u32 epoch=fixture_bind(&a,0);CHECK(fixture_bind(&b,0)==epoch);
    take(&a,epoch,4048,7,4);u32 id=snapshot.snapshot_id;
    CHECK(snapshot.total_len==GPON_MIB_MAX_DATA);
    for(unsigned off=0;off<GPON_MIB_MAX_DATA;off+=4096) {
        snapshot=(struct gpon_mib_snapshot){.class_id=4048,.instance=7,.attribute=4,
            .epoch=epoch,.op=GPON_MIB_SNAPSHOT_READ,.snapshot_id=id,.offset=off,.length=4096};
        CHECK(!fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot));
        CHECK(snapshot.value_len==4096 && snapshot.total_len==GPON_MIB_MAX_DATA);
        CHECK(!memcmp(snapshot.value,fixture_input.profile.data+off,4096));
    }
    snapshot=(struct gpon_mib_snapshot){.class_id=2000,.instance=9,.epoch=epoch,.op=GPON_MIB_SNAPSHOT_BODY};
    CHECK(!fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot));
    CHECK(snapshot.total_len==4 && snapshot.value_len==4 && !snapshot.snapshot_id);
    CHECK(!memcmp(snapshot.value,"\x31\x24\xff\x87",4));
    for(unsigned i=4;i<sizeof(snapshot.value);i++)CHECK(!snapshot.value[i]);
    take(&b,epoch,171,1,6);u32 bid=snapshot.snapshot_id;
    CHECK(snapshot.total_len==48);
    snapshot=(struct gpon_mib_snapshot){.class_id=171,.instance=1,.attribute=6,
        .epoch=epoch,.op=GPON_MIB_SNAPSHOT_READ,.snapshot_id=bid,.length=1};
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EINVAL);
    snapshot=(struct gpon_mib_snapshot){.class_id=4048,.instance=7,.attribute=4,
        .epoch=epoch,.op=GPON_MIB_SNAPSHOT_READ,.snapshot_id=id,.length=1};
    CHECK(!fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)); /* BODY left A intact */
    snapshot.offset=0xffffffffU; snapshot.length=1;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EINVAL);
    snapshot.offset=GPON_MIB_MAX_DATA;snapshot.length=1;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EINVAL);
    snapshot.offset=0;snapshot.length=4097;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EINVAL);
    snapshot.length=0;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EINVAL);
    snapshot.length=1;snapshot.snapshot_id=0;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EAGAIN);
    snapshot=(struct gpon_mib_snapshot){.class_id=309,.instance=3,.attribute=7,
        .epoch=epoch,.op=GPON_MIB_SNAPSHOT_TAKE};
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EOPNOTSUPP);
    snapshot=(struct gpon_mib_snapshot){.class_id=4048,.instance=7,.attribute=4,
        .epoch=epoch,.op=GPON_MIB_SNAPSHOT_READ,.snapshot_id=id,.length=1};
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EAGAIN);
    take(&a,epoch,4048,7,4);CHECK(snapshot.snapshot_id!=id);
    id=snapshot.snapshot_id;
    /* Structural reinitialization invalidates a frozen snapshot as well. */
    omci_onu_reinit(&fixture_onu,(const u8*)"TEST2222",0);
    snapshot=(struct gpon_mib_snapshot){.class_id=4048,.instance=7,.attribute=4,
        .epoch=epoch,.op=GPON_MIB_SNAPSHOT_READ,.snapshot_id=id,.length=1};
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EAGAIN);
    fixture_close_file(&a);fixture_close_file(&b);fixture_finish();
}

static void errors_and_purity(void)
{
    fixture_start();
    struct file a=fixture_open_file();
    struct gpon_mib_dump view={.count=1};
    unsigned live=live_allocations;
    fail_allocation=allocations+1;
    CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-ENOMEM);
    CHECK(live_allocations==live);fail_allocation=0;
    fail_copy_in=true;CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-EFAULT);
    CHECK(live_allocations==live);
    copy_out_mutex=&((struct luna_mib_context*)a.private_data)->lock;
    fail_copy_out=true;CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-EFAULT);
    copy_out_mutex=NULL;
    CHECK(!((struct luna_mib_context*)a.private_data)->bound);
    view.count=0;CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-EINVAL);
    view.count=65;CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-EINVAL);
    view.count=1;view.reserved=1;CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-EINVAL);
    view.reserved=0;view.reserved2=1;CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-EINVAL);
    view.reserved2=0;view.reserved3=1;CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-EINVAL);
    view.reserved3=0;view.after_attribute=17;CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-EINVAL);
    view.after_attribute=0;cap_admin=false;
    CHECK(fixture_ioctl(&a,GPON_MIB_DUMP,&view)==-EPERM);
    CHECK(fixture_ioctl(&a,GPON_MIB_QUERY,&scalar)==-EPERM);
    CHECK(luna_mib_write(&a,(const char*)&fixture_input.profile,sizeof(fixture_input.profile),NULL)==-EPERM);
    cap_admin=true;u32 epoch=fixture_bind(&a,0);
    fail_allocation=allocations+2;
    snapshot=(struct gpon_mib_snapshot){.class_id=4048,.instance=7,.attribute=4,
        .epoch=epoch,.op=GPON_MIB_SNAPSHOT_TAKE};
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-ENOMEM);
    CHECK(live_allocations==live);fail_allocation=0;
    take(&a,epoch,4048,7,4);
    struct gpon_mib_snapshot malformed=snapshot;
    malformed.snapshot_id=0;malformed.length=1;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&malformed)==-EINVAL);
    malformed=snapshot;malformed.snapshot_id=0;malformed.offset=1;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&malformed)==-EINVAL);
    malformed=snapshot; /* TAKE must not echo an older capture's ID. */
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&malformed)==-EINVAL);
    snapshot=(struct gpon_mib_snapshot){.class_id=4048,.instance=7,.attribute=4,
        .epoch=epoch,.op=GPON_MIB_SNAPSHOT_READ,.snapshot_id=snapshot.snapshot_id,.length=1};
    fail_copy_out=true;CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EFAULT);
    CHECK(!fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot));
    for(unsigned i=1;i<sizeof(snapshot.value);i++)CHECK(!snapshot.value[i]);
    snapshot.reserved[0]=1;CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EINVAL);
    snapshot.reserved[0]=0;snapshot.reserved[1]=1;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EINVAL);
    snapshot.reserved[1]=0;snapshot.op=4;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EINVAL);
    static struct omci_onu before;
    fixture_onu.mds=53;fixture_onu.audit_reads=2;fixture_onu.mds_adapt_reads=1;
    before=fixture_onu;
    struct gpon_mib_query mds={.class_id=2,.attribute=1};
    CHECK(!fixture_ioctl(&a,GPON_MIB_QUERY,&mds));
    CHECK(!mds.result && mds.value[0]==53 && !memcmp(&before,&fixture_onu,sizeof(before)));
    fixture_close_file(&a);fixture_finish();
}

static void empty_snapshot(void)
{
    fixture_start();struct file a=fixture_open_file();
    fixture_input.profile.rules[1].length=0;
    fixture_input.profile.data_size=0;
    CHECK(luna_mib_write(&a,(const char*)&fixture_input.profile,
        sizeof(fixture_input.profile),NULL)==sizeof(fixture_input.profile));
    u32 epoch=fixture_bind(&a,0);
    take(&a,epoch,4048,7,4);u32 id=snapshot.snapshot_id;
    CHECK(!snapshot.total_len);
    CHECK(((struct luna_mib_context*)a.private_data)->snapshot_valid);
    snapshot.op=GPON_MIB_SNAPSHOT_READ;snapshot.length=1;
    CHECK(fixture_ioctl(&a,GPON_MIB_SNAPSHOT,&snapshot)==-EINVAL);
    take(&a,epoch,4048,7,4);
    CHECK(snapshot.snapshot_id!=id && !snapshot.total_len);
    fixture_close_file(&a);fixture_finish();
}

static void generation_updates(void)
{
    fixture_start();struct file a=fixture_open_file();u32 epoch=fixture_bind(&a,0);
    u32 generation=fixture_onu.mib_value_gen;
    u8 mac[6]={2,0,0,0,0,0x11};
    omci_onu_set_wan_mac(&fixture_onu,mac);
    CHECK(fixture_onu.mib_value_gen==omci_mib_generation_next(generation));
    CHECK(fixture_onu.mib_epoch==epoch);
    generation=fixture_onu.mib_value_gen;
    omci_onu_set_wan_mac(&fixture_onu,mac);
    CHECK(fixture_onu.mib_value_gen==generation);
    CHECK(!fixture_ioctl(&a,GPON_MIB_QUERY,&scalar));
    /* An opaque Set that expands retained bytes changes dump metadata. */
    u8 request[OMCI_LEN]={0},response[OMCI_LEN];struct omci_accepted accepted;
    omci_put_be16(request,0x1243);request[2]=0x40|OMCI_MT_SET;request[3]=0x0a;
    omci_put_be16(request+4,2000);omci_put_be16(request+6,9);
    omci_put_be16(request+8,OMCI_ATTR_BIT(1));request[10]=0x5a;
    omci_finalize(request);
    CHECK(omci_onu_input_ex(&fixture_onu,request,OMCI_LEN,response,&accepted)==OMCI_LEN);
    CHECK(response[8]==OMCI_RC_OK && accepted.kind==OMCI_ACCEPT_CONFIG);
    CHECK(fixture_onu.mib_epoch!=epoch);
    CHECK(fixture_ioctl(&a,GPON_MIB_QUERY,&scalar)==-EAGAIN);
    CHECK(fixture_onu.mib_value_gen!=generation);
    fixture_close_file(&a);fixture_finish();
}

static void malformed_profiles(void)
{
    fixture_start();struct file a=fixture_open_file();
    struct gpon_mib_profile *p=&fixture_input.profile,*saved=luna_mib_profile;
    u32 epoch=fixture_onu.mib_epoch;
    size_t length=sizeof(*p)+GPON_MIB_MAX_DATA;
    p->data_size=0xffffffffU;
    CHECK(luna_mib_write(&a,(const char*)p,length,NULL)==-EINVAL);
    p->data_size=GPON_MIB_MAX_DATA;p->count=GPON_MIB_MAX_RULES+1;
    CHECK(luna_mib_write(&a,(const char*)p,length,NULL)==-EINVAL);
    p->count=2;p->rules[1].offset=0xfff0;p->rules[1].length=0x20;
    CHECK(luna_mib_write(&a,(const char*)p,length,NULL)==-EINVAL);
    p->rules[1].offset=0;p->rules[1].length=GPON_MIB_MAX_DATA;
    p->data_size=1;
    CHECK(luna_mib_write(&a,(const char*)p,length,NULL)==-EINVAL);
    CHECK(luna_mib_write(&a,(const char*)p,sizeof(*p)-1,NULL)==-EMSGSIZE);
    CHECK(luna_mib_profile==saved && fixture_onu.mib_epoch==epoch);
    CHECK(live_allocations==2); /* saved profile and open context only */
    fixture_close_file(&a);fixture_finish();
}

#ifndef __mips__
#include <fcntl.h>
#include <stdarg.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <limits.h>
static struct file cli_file;
static bool cli_opened;
static const char *fault;
static unsigned cli_queries,cli_dumps;

static int cli_open(const char *name,int flags,...)
{
    (void)flags;CHECK(!strcmp(name,GPON_MIB_DEVICE));
    if(fault && !strcmp(fault,"open")) {errno=ENOENT;return -1;}
    CHECK(!cli_opened);cli_file=fixture_open_file();cli_opened=true;return 4000;
}
static int cli_close(int fd)
{
    CHECK(fd==4000 && cli_opened);fixture_close_file(&cli_file);cli_opened=false;return 0;
}
static int cli_ioctl(int fd,unsigned long command,...)
{
    va_list ap;va_start(ap,command);void *arg=va_arg(ap,void*);va_end(ap);
    CHECK(fd==4000 && cli_opened);
    if(command==GPON_MIB_QUERY)cli_queries++;
    if(command==GPON_MIB_DUMP)cli_dumps++;
    if(fault && ((!strcmp(fault,"query-reset") && command==GPON_MIB_QUERY && cli_queries==2) ||
        (!strcmp(fault,"read-reset") && command==GPON_MIB_SNAPSHOT &&
         ((struct gpon_mib_snapshot*)arg)->op==GPON_MIB_SNAPSHOT_READ)))
        omci_onu_reinit(&fixture_onu,(const u8*)"TEST3333",0);
    if(fault && !strcmp(fault,"owner-replaced") && command==GPON_MIB_QUERY && cli_queries==2)
        luna_mib_incarnation=omci_mib_generation_next(luna_mib_incarnation);
    long rc;
    if(fault && !strcmp(fault,"old-kernel") && command==GPON_MIB_DUMP)rc=-ENOTTY;
    else rc=fixture_ioctl(&cli_file,command,arg);
    if(rc<0) {errno=(int)-rc;return -1;}
    if(fault && command==GPON_MIB_DUMP && cli_dumps==1) {
        struct gpon_mib_dump *d=arg;
        if(!strcmp(fault,"duplicate")) {CHECK(d->count>=2);d->entries[1]=d->entries[0];}
        if(!strcmp(fault,"count"))d->count=65;
        if(!strcmp(fault,"epoch"))d->epoch=0;
        if(!strcmp(fault,"flags")) {CHECK(d->count);d->entries[0].flags|=0x80;}
        if(!strcmp(fault,"stall")) {d->count=0;d->status=GPON_MIB_DUMP_MORE;}
    }
    if(fault && !strcmp(fault,"scalar-length") && command==GPON_MIB_QUERY)
        ((struct gpon_mib_query*)arg)->length=0xffffffffU;
    if(fault && command==GPON_MIB_SNAPSHOT) {
        struct gpon_mib_snapshot *s=arg;
        if(!strcmp(fault,"table-length") && s->op==GPON_MIB_SNAPSHOT_TAKE)s->total_len=GPON_MIB_MAX_DATA+1;
        if(!strcmp(fault,"cookie") && s->op==GPON_MIB_SNAPSHOT_READ)s->snapshot_id++;
        if(!strcmp(fault,"read-length") && s->op==GPON_MIB_SNAPSHOT_READ)s->value_len=4097;
    }
    return 0;
}
#define main omci_mib_cli_main
#define open cli_open
#define close cli_close
#define ioctl cli_ioctl
#include "../../package/utils/omci-mib/src/omci-mib.c"
#undef main
#undef open
#undef close
#undef ioctl

struct race_arg { struct file *file;u32 epoch;bool large; };
static void *race_snapshot(void *pointer)
{
    struct race_arg *a=pointer;
    for(unsigned i=0;i<300;i++) {
        struct gpon_mib_snapshot s={.class_id=a->large?4048:171,.instance=a->large?7:1,
            .attribute=a->large?4:6,.epoch=a->epoch,.op=GPON_MIB_SNAPSHOT_TAKE};
        CHECK(!fixture_ioctl(a->file,GPON_MIB_SNAPSHOT,&s));
        u32 total=s.total_len;
        s.op=GPON_MIB_SNAPSHOT_READ;s.length=a->large?4096:48;
        long rc=fixture_ioctl(a->file,GPON_MIB_SNAPSHOT,&s);
        CHECK(!rc || rc==-EAGAIN);
        if(!rc) {
            CHECK(s.total_len==total && s.value_len==s.length);
            if(a->large)CHECK(!memcmp(s.value,fixture_input.profile.data,4096));
        }
    }
    return NULL;
}
static void simultaneous_snapshots(void)
{
    fixture_start();struct file a=fixture_open_file();u32 epoch=fixture_bind(&a,0);
    struct race_arg args[2]={{&a,epoch,true},{&a,epoch,false}};
    pthread_t threads[2];
    for(unsigned i=0;i<2;i++)CHECK(!pthread_create(&threads[i],NULL,race_snapshot,&args[i]));
    for(unsigned i=0;i<2;i++)CHECK(!pthread_join(threads[i],NULL));
    fixture_close_file(&a);fixture_finish();
}
#endif

#ifdef __mips__
int main(void)
#else
int main(int argc,char **argv)
#endif
{
#ifndef __mips__
    if(argc>1) {
        fixture_start();fault=getenv("HG1_MIB_FAULT");
        if(fault && !strcmp(fault,"dropped"))fixture_onu.rows_dropped=1;
        static struct omci_onu before;before=fixture_onu;
        int rc=omci_mib_cli_main(argc,argv);
        CHECK(!cli_opened);
        if(!fault || (!strcmp(fault,"dropped")))CHECK(!memcmp(&before,&fixture_onu,sizeof(before)));
        fixture_finish();return rc;
    }
#endif
    binding_and_lifetime();snapshots_and_bounds();errors_and_purity();empty_snapshot();
    generation_updates();malformed_profiles();
#ifndef __mips__
    simultaneous_snapshots();
#endif
    CHECK(checks>10000);
    puts("MIB device: bound scalar reads, epochs, owner reuse, snapshots, bounds, failures and read purity passed.");
    return 0;
}
