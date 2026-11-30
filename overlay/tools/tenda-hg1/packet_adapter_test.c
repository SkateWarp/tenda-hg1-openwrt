/* SPDX-License-Identifier: GPL-2.0-only */
/* Real MIB transactions, compiler and Luna publication adapter. Hardware
 * ownership/readback and the Linux spinlock/parameter API are test boundaries. */
#define HG1_PACKET_ADAPTER_TEST
#define main unused_model_main
#include "omci_service_test.c"
#undef main

#define LUNA_SVC_N 60
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define LUNA_IDLE_TCONT_N 8
#define LUNA_IDLE_TCONT_FIRST 8
#define GPON_DATA_FLOW 1
#define GPON_MCAST_FLOW 2
#define GPON_MCAST_GEM 4095
#define DEFINE_SPINLOCK(name) unsigned name
#define EXPORT_SYMBOL(name)
#define MODULE_PARM_DESC(name, text)
#define module_param_cb(name,ops,arg,mode)
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
static unsigned lock_depth, lock_acquisitions;
#define spin_lock_irqsave(lock,flags) do {(void)(lock);(flags)=0;lock_acquisitions++;CHECK(!lock_depth++);} while(0)
#define spin_unlock_irqrestore(lock,flags) do {(void)(lock);(void)(flags);CHECK(lock_depth--==1);} while(0)
struct kernel_param {void *arg;};
struct kernel_param_ops {int (*set)(const char *,const struct kernel_param *);int (*get)(char *,const struct kernel_param *);};
static int param_get_ushort(char *buf,const struct kernel_param *p) {return 0;}
static int kstrtou16(const char *s,unsigned base,u16 *value)
{
    unsigned n=0;(void)base;
    if(!*s)return -EINVAL;
    for(;*s;s++){if(*s<'0'||*s>'9')return -EINVAL;n=n*10+*s-'0';if(n>65535)return -ERANGE;}
    *value=n;return 0;
}
static struct {struct omci_onu *onu;} luna_omci;
static struct {struct {u16 gem,alloc;bool installed;} armed;} luna_data;
static bool luna_packet_enabled, data_ready;
static bool luna_hg1 = true, luna_receive_admitted;
static bool luna_svc_downstream[60];
static bool luna_svc_owned[60],luna_svc_ready[60],luna_idle_owned[8],luna_idle_ready[8];
static u16 luna_svc_gem[60],luna_idle_alloc[8];
static u8 luna_svc_tcont[60];
static unsigned luna_rx_binding_lock;
static u16 gpon_omcc_gem_port = 7;
static bool luna_rx_valid[128];
static u16 luna_rx_gem[128];
static int luna_alloc_slot(u8 t) {return t>=8&&t<16?t-8:-EINVAL;}
static u8 luna_svc_flow(unsigned i) {return 4+i;}
static bool luna_gpon_data_ready(void) {return data_ready;}
#define LUNA_DS_FLOWS 128
#define LUNA_DS_UNUSED 0
#define LUNA_DS_APPLIED 2
#define pr_warn_ratelimited(...) ((void)0)
static struct {u8 state[128],attributes[128];u16 port[128];} luna_ds_crypto;
static unsigned ds_installs,ds_retires;
static int ds_error;
static int luna_svc_downstream_install(unsigned i,u16 gem,u8 attributes)
{
    CHECK(!lock_depth && !luna_svc_owned[i] && attributes>=2 && attributes<=3);
    ds_installs++;
    if(ds_error)return ds_error;
    luna_svc_owned[i]=luna_svc_ready[i]=luna_svc_downstream[i]=true;
    luna_svc_gem[i]=gem;luna_svc_tcont[i]=0;
    luna_ds_crypto.state[4+i]=LUNA_DS_APPLIED;luna_ds_crypto.port[4+i]=gem;
    luna_ds_crypto.attributes[4+i]=attributes;
    luna_rx_valid[4+i]=true;luna_rx_gem[4+i]=gem;return 0;
}
/* Slot ordering and register failure paths are covered in service_pool_test. */
static int luna_svc_downstream_assign(u16 gem, u8 attributes)
{
    for (unsigned i = 0; i < LUNA_SVC_N; i++)
        if (!luna_svc_owned[i]) {
            int rc = luna_svc_downstream_install(i, gem, attributes);
            if (rc != -EBUSY)
                return rc;
        }
    return -EBUSY;
}
static int luna_svc_teardown(unsigned i)
{
    CHECK(!lock_depth && luna_svc_downstream[i]);ds_retires++;
    luna_svc_ready[i]=false;luna_rx_valid[4+i]=false;
    if(ds_error)return ds_error;
    luna_svc_owned[i]=luna_svc_downstream[i]=false;luna_ds_crypto.state[4+i]=LUNA_DS_UNUSED;return 0;
}
static int bosa_lock, luna_fsm_lock, retire_error;
static bool leased;
static void mutex_lock(int *l) { CHECK(l == &bosa_lock && !bosa_lock && !luna_fsm_lock); *l=1; }
static void mutex_unlock(int *l) { CHECK(*l && !luna_fsm_lock); *l=0; }
static void spin_lock_bh(int *l) { CHECK(bosa_lock && l == &luna_fsm_lock && !*l); *l=1; }
static void spin_unlock_bh(int *l) { CHECK(*l && bosa_lock); *l=0; }
static bool luna_lease_read(void *token) { (void)token; return leased; }
static int luna_data_offload_quiesce(bool wait)
{
    CHECK(!wait && bosa_lock && luna_fsm_lock && !lock_depth);
    if (!retire_error) leased=false;
    return retire_error;
}
#include "luna_packet_policy.inc"

static struct omci_vlan_service requested[64];
static unsigned cases;
static void fresh(bool veip)
{
    u8 alloc[]={3,232},mode=5;
    struct gpon_ext_vlan_row row={.f_out_pri=15,.f_in_pri=8,.f_out_vid=4096,.f_in_vid=100,
        .t_remove=1,.t_out_pri=15,.t_in_pri=8,.t_in_vid=500,.t_in_tpid=4};
    simple(veip);set(262,0x8001,OMCI_ATTR_BIT(1),alloc,2,OMCI_RC_OK);
    evto(1,veip?10:2,veip?OMCI_VEIP_INST:0x101);evto_rule(1,&row);
    set(171,1,OMCI_ATTR_BIT(5),&mode,1,OMCI_RC_OK);
    memset(&luna_packet_runtime,0,sizeof(luna_packet_runtime));
    memset(&luna_data,0,sizeof(luna_data));
    memset(luna_svc_downstream,0,sizeof(luna_svc_downstream));
    memset(&luna_ds_crypto,0,sizeof(luna_ds_crypto));ds_installs=ds_retires=0;ds_error=0;
    memset(luna_svc_owned,0,sizeof(luna_svc_owned));memset(luna_svc_ready,0,sizeof(luna_svc_ready));
    memset(luna_idle_owned,0,sizeof(luna_idle_owned));memset(luna_idle_ready,0,sizeof(luna_idle_ready));
    memset(luna_rx_valid,0,sizeof(luna_rx_valid));
    luna_omci.onu=&onu;hg1_packet_uni=0;data_ready=true;luna_packet_enabled=false;
    luna_hg1=true;luna_receive_admitted=false;
    memset(&luna_manual_receive,0,sizeof(luna_manual_receive));
    luna_manual_receive.error=-ENODEV;
    luna_gpon_packet_enable(true);
    CHECK(luna_packet_compile(requested,64)==1);
    CHECK(requested[0].alloc_known && requested[0].alloc_id==1000 && requested[0].gem_port==500);
    CHECK(!requested[0].td_us_set && !requested[0].td_ds_set);
    luna_packet_candidate_withdraw();
}
static void frame(u8 bytes[64],u16 vid)
{
    memset(bytes,0xa7,64);bytes[12]=0x81;bytes[13]=0;bytes[14]=vid>>8;bytes[15]=vid;
    bytes[16]=0x88;bytes[17]=0x8e;
}
static u8 first_route_state(const struct omci_service_policy *p)
{
    u8 installed[OMCI_POLICY_ROUTES];
    luna_packet_route_snapshot(p, installed);
    return installed[0];
}

static void direction_snapshot(void)
{
    u8 installed[OMCI_POLICY_ROUTES], expected[OMCI_POLICY_ROUTES];
    unsigned i, before;

    fresh(true);
    luna_packet_candidate.routes = OMCI_POLICY_ROUTES;
    luna_packet_runtime.policy = luna_packet_candidate;
    for (i = 0; i < OMCI_POLICY_ROUTES; i++) {
        expected[i] = i % 4;
        luna_packet_runtime.installed[i] = expected[i];
    }
    before = lock_acquisitions;
    luna_packet_route_snapshot(&luna_packet_candidate, installed);
    CHECK(lock_acquisitions == before + 1 && !lock_depth);
    memset(luna_packet_runtime.installed, 0, sizeof(installed));
    CHECK(!memcmp(expected, installed, sizeof(installed)));

    memset(expected, 0, sizeof(expected));
    memset(luna_packet_runtime.installed, 3, sizeof(installed));
    luna_packet_candidate.route[0].path.gem_port++;
    luna_packet_route_snapshot(&luna_packet_candidate, installed);
    CHECK(!memcmp(expected, installed, sizeof(installed)));
    luna_packet_candidate = luna_packet_runtime.policy;
    data_ready = false;
    memset(installed, 3, sizeof(installed));
    luna_packet_route_snapshot(&luna_packet_candidate, installed);
    CHECK(!memcmp(expected, installed, sizeof(installed)));
    data_ready = true;
    luna_packet_candidate.ready = false;
    before = lock_acquisitions;
    luna_packet_route_snapshot(&luna_packet_candidate, installed);
    CHECK(lock_acquisitions == before && !memcmp(expected, installed, sizeof(installed)));
    cases++;
}

static void owner_cases(void)
{
    for(unsigned veip=0;veip<2;veip++) {
        struct omci_packet_decision d,before;u8 bytes[64];
        fresh(veip);frame(bytes,100);memset(&d,0xa5,sizeof(d));before=d;
        CHECK(!luna_packet_publish());
        CHECK(!luna_gpon_packet_prepare(bytes,64,false,0,&d) && !memcmp(&d,&before,sizeof(d)));
        luna_data.armed.gem=500;luna_data.armed.alloc=1000;luna_data.armed.installed=true;
        CHECK(luna_packet_publish());
        CHECK(first_route_state(&luna_packet_candidate)==1);
        CHECK(luna_gpon_packet_prepare(bytes,64,false,0,&d) && d.flow==1 && d.packet.tag[0].tci==500);
        CHECK(luna_gpon_packet_validate(&d));u64 generation=d.generation;
        CHECK(luna_packet_publish() && luna_packet_runtime.generation==generation);
        frame(bytes,500);CHECK(!luna_gpon_packet_prepare(bytes,64,true,500,&d));
        luna_rx_valid[1]=true;luna_rx_gem[1]=500;CHECK(luna_packet_publish());
        CHECK(first_route_state(&luna_packet_candidate)==3);
        CHECK(luna_gpon_packet_prepare(bytes,64,true,500,&d) && d.packet.tag[0].tci==100);
        before=d;CHECK(!luna_gpon_packet_prepare(bytes,64,true,501,&d) && !memcmp(&d,&before,sizeof(d)));
        luna_packet_withdraw_flow(1);CHECK(!luna_gpon_packet_validate(&d));
        CHECK(luna_packet_publish());CHECK(luna_gpon_packet_prepare(bytes,64,true,500,&d));
        data_ready=false;CHECK(!luna_gpon_packet_validate(&d));data_ready=true;
        luna_gpon_packet_enable(false);CHECK(!luna_gpon_packet_validate(&d));
        luna_gpon_packet_enable(true);CHECK(!luna_gpon_packet_prepare(bytes,64,true,500,&d));
        CHECK(luna_packet_publish());
        /* Accepted changes withdraw the old generation before resources move. */
        u8 zero[2]={0};set(268,1,OMCI_ATTR_BIT(1),zero,2,OMCI_RC_OK);
        CHECK(luna_packet_compile(requested,64)==1 && requested[0].gem_port==0);
        luna_packet_candidate_withdraw();CHECK(!luna_gpon_packet_validate(&d));
        CHECK(!luna_packet_publish());
        luna_data.armed.installed=false;luna_svc_owned[0]=luna_svc_ready[0]=true;
        luna_svc_tcont[0]=8;luna_idle_owned[0]=luna_idle_ready[0]=true;luna_idle_alloc[0]=1000;
        luna_svc_gem[0]=0;luna_rx_valid[4]=true;luna_rx_gem[4]=0;
        CHECK(luna_packet_publish());frame(bytes,100);
        CHECK(luna_gpon_packet_prepare(bytes,64,false,0,&d) && d.flow==4);
        luna_idle_ready[0]=false;CHECK(!luna_packet_publish() && !luna_gpon_packet_validate(&d));
        luna_idle_ready[0]=true;CHECK(luna_packet_publish());
        /* Rebuilding a different diagnostic cannot inherit installed flags. */
        policy=luna_packet_candidate;policy.route[0].path.gem_port=2;
        CHECK(!first_route_state(&policy));
        luna_packet_runtime.generation=~(u64)0;
        luna_packet_withdraw();CHECK(!luna_packet_publish() && luna_packet_error==-EOVERFLOW);
        cases++;
    }
}
static void endpoint_cases(void)
{
    struct kernel_param parameter={&hg1_packet_uni};
    fresh(true);
    leased=true; retire_error=-EAGAIN;
    CHECK(hg1_packet_uni_set("11",&parameter)==-EAGAIN && hg1_packet_uni!=11);
    retire_error=-EIO;
    CHECK(hg1_packet_uni_set("11",&parameter)==-EIO && hg1_packet_uni!=11);
    retire_error=0;
    CHECK(!hg1_packet_uni_set("11",&parameter) && !leased);
    CHECK(!luna_packet_compile(requested,64) && luna_packet_error==-ENOENT);
    CHECK(!luna_packet_publish());CHECK(!hg1_packet_uni_set("329",&parameter));
    CHECK(luna_packet_compile(requested,64)==1);
    CHECK(hg1_packet_uni_set("12",&parameter)==-EINVAL && hg1_packet_uni==329);
    CHECK(hg1_packet_uni_set("65536",&parameter)==-ERANGE);
    CHECK(!hg1_packet_uni_set("0",&parameter));
    CHECK(!luna_packet_publish() && luna_packet_error==-EAGAIN);
    CHECK(luna_packet_compile(requested,64)==1);
    CHECK(!luna_packet_compile(requested,0) && luna_packet_error==-ENOSPC);
    luna_omci.onu=NULL;CHECK(!luna_packet_compile(requested,64) && luna_packet_error==-ENODEV);
    CHECK(!luna_packet_publish());cases++;
}
static void ambiguous_resources(void)
{
    struct omci_runtime_owner owners[2]={{500,1000,1,3},{500,1000,4,3}};
    struct omci_packet_decision d;u8 bytes[64];
    fresh(true);frame(bytes,100);
    /* Two claimed hardware flows for one route cannot select an owner. */
    const struct omci_service_endpoints endpoint = {.veip=OMCI_VEIP_INST,.veip_present=true};
    CHECK(!omci_runtime_publish(&luna_packet_runtime,&luna_packet_candidate,owners,2,&endpoint,false));
    CHECK(!omci_runtime_active(&luna_packet_runtime));
    /* A matching but uninstalled alternative remains an ambiguity. */
    policy=luna_packet_candidate;policy.routes=2;policy.route[1]=policy.route[0];
    policy.route[1].path.gem_port=501;
    CHECK(!omci_runtime_publish(&luna_packet_runtime,&policy,owners,1,&endpoint,false));
    CHECK(omci_runtime_active(&luna_packet_runtime));
    CHECK(omci_runtime_prepare(&luna_packet_runtime,bytes,64,false,0,&d)==OMCI_POLICY_AMBIGUOUS);
    owners[0].alloc=999;
    CHECK(!omci_runtime_publish(&luna_packet_runtime,&luna_packet_candidate,owners,1,&endpoint,false));
    CHECK(luna_packet_runtime.installed[0]==2);
    CHECK(omci_runtime_prepare(&luna_packet_runtime,bytes,64,false,0,&d)==OMCI_POLICY_DISCARD);
    frame(bytes,500);
    CHECK(omci_runtime_prepare(&luna_packet_runtime,bytes,64,true,500,&d)==OMCI_POLICY_FORWARD);
    CHECK(omci_runtime_publish(&luna_packet_runtime,&luna_packet_candidate,owners,129,&endpoint,false)==-EINVAL);
    CHECK(!omci_runtime_validate(&luna_packet_runtime,&d));cases++;
}
static void reserved_gems(void)
{
    for(unsigned veip=0;veip<2;veip++) {
        struct omci_packet_decision d;u8 bytes[64],management[]={0,7},multicast[]={15,255};
        fresh(veip);set(268,1,OMCI_ATTR_BIT(1),management,2,OMCI_RC_OK);
        CHECK(!luna_packet_compile(requested,64) && luna_packet_error==-EADDRINUSE);
        luna_data.armed.installed=true;luna_data.armed.gem=7;luna_data.armed.alloc=1000;
        CHECK(!luna_packet_publish());
        fresh(veip);set(268,1,OMCI_ATTR_BIT(1),multicast,2,OMCI_RC_OK);
        CHECK(!luna_packet_compile(requested,64) && !luna_packet_error);
        CHECK(!luna_packet_requests_alloc(1000));
        luna_data.armed.installed=true;luna_data.armed.gem=4095;luna_data.armed.alloc=1000;
        CHECK(!luna_packet_publish());
        luna_rx_valid[2]=true;luna_rx_gem[2]=4095;CHECK(luna_packet_publish());
        CHECK(first_route_state(&luna_packet_candidate)==2);
        frame(bytes,100);CHECK(!luna_gpon_packet_prepare(bytes,64,false,0,&d));
        frame(bytes,500);CHECK(luna_gpon_packet_prepare(bytes,64,true,4095,&d) && d.flow==2);
        cases++;
    }
}
static void allocation_authority(void)
{
    fresh(true);onu.farend=OMCI_FAREND_GENERIC;
    CHECK(luna_packet_compile(requested,64)==1 && !luna_packet_requests_alloc(1000));
    onu.farend=OMCI_FAREND_ZTE;
    CHECK(luna_packet_compile(requested,64)==1 && luna_packet_requests_alloc(1000));
    CHECK(!luna_packet_requests_alloc(1001));
    luna_gpon_packet_enable(false);CHECK(!luna_packet_requests_alloc(1000));
    luna_gpon_packet_enable(true);
    u8 locked=1;set(329,OMCI_VEIP_INST,OMCI_ATTR_BIT(1),&locked,1,OMCI_RC_OK);
    CHECK(!luna_packet_compile(requested,64) && !luna_packet_requests_alloc(1000));cases++;
}
static void downstream_policy(void)
{
    for(unsigned veip=0;veip<2;veip++) for(unsigned kind=0;kind<4;kind++) {
        struct omci_packet_decision d;u8 bytes[64],dir=2,gem[2]={0,0},unknown[2]={0xff,0xff};
        fresh(veip);
        if(kind==0)gem[1]=0;else if(kind==1){gem[0]=15;gem[1]=255;}else{gem[0]=1;gem[1]=244;}
        set(268,1,OMCI_ATTR_BIT(1),gem,2,OMCI_RC_OK);
        set(268,1,OMCI_ATTR_BIT(3),&dir,1,OMCI_RC_OK);
        set(262,0x8001,OMCI_ATTR_BIT(1),unknown,2,OMCI_RC_OK);
        if(kind==3){del(266,1);iw(281,1,1,0,0);del(47,1);port(1,1,6,1);}
        CHECK(!luna_packet_compile(requested,64) && !luna_packet_error);
        u16 id=(u16)gem[0]<<8|gem[1];
        CHECK(luna_packet_downstream_attributes(id)==((kind==1||kind==3)?3:2));
        CHECK(!luna_packet_requests_alloc(1000));
        ds_error=-EAGAIN;luna_packet_downstream_sync();CHECK(!luna_packet_publish());
        ds_error=0;luna_packet_downstream_sync();CHECK(luna_svc_downstream[0]);
        CHECK(luna_packet_publish() && first_route_state(&luna_packet_candidate)==2);
        unsigned before=ds_installs;luna_packet_downstream_sync();CHECK(ds_installs==before);
        frame(bytes,500);CHECK(luna_gpon_packet_prepare(bytes,64,true,id,&d) && d.flow==4);
        frame(bytes,100);CHECK(!luna_gpon_packet_prepare(bytes,64,false,0,&d));
        luna_svc_ready[0]=false;CHECK(!luna_packet_publish());luna_packet_downstream_sync();
        CHECK(luna_packet_publish());
        /* Removing the MIB path retires even a downstream owner with no allocation. */
        del(kind==3?281:266,1);CHECK(!luna_packet_compile(requested,64));
        luna_packet_candidate_withdraw();CHECK(!luna_gpon_packet_validate(&d));
        ds_error=-EIO;luna_packet_downstream_sync();CHECK(luna_svc_owned[0] && !luna_svc_ready[0]);
        ds_error=0;luna_packet_downstream_sync();CHECK(!luna_svc_owned[0]);cases++;
    }
    fresh(true);luna_packet_downstream_sync();CHECK(luna_svc_owned[0]);
    /* This bidirectional service receives before its allocation is granted. */
    CHECK(luna_packet_publish() && first_route_state(&luna_packet_candidate)==2);
    luna_gpon_packet_enable(false);luna_packet_downstream_sync();CHECK(!luna_svc_owned[0]);cases++;
    fresh(true);
    luna_ds_crypto.state[1]=LUNA_DS_APPLIED;luna_ds_crypto.port[1]=500;
    luna_packet_downstream_sync();CHECK(!ds_installs);cases++;
}

static void manual_receive_cases(void)
{
    for(unsigned veip=0;veip<2;veip++) for(unsigned kind=0;kind<4;kind++) {
        u8 dir=kind==3?3:2,gem[2]={0,0},unknown[2]={0xff,0xff};
        struct omci_packet_decision decision;u8 bytes[64];
        fresh(veip);luna_gpon_packet_enable(false);data_ready=false;
        if(kind==1){gem[0]=15;gem[1]=255;}else if(kind>=2){gem[0]=1;gem[1]=244;}
        set(268,1,OMCI_ATTR_BIT(1),gem,2,OMCI_RC_OK);
        set(268,1,OMCI_ATTR_BIT(3),&dir,1,OMCI_RC_OK);
        set(262,0x8001,OMCI_ATTR_BIT(1),unknown,2,OMCI_RC_OK);
        if(kind==2){del(266,1);iw(281,1,1,0,0);del(47,1);port(1,1,6,1);}
        luna_manual_receive_compile();
        u16 id=(u16)gem[0]<<8|gem[1];
        CHECK(!luna_manual_receive.error && luna_manual_receive.count==1);
        CHECK(luna_manual_receive.uni_class==(veip?329:11));
        CHECK(luna_packet_downstream_attributes(id)==((kind==1||kind==2)?3:2));
        CHECK(!luna_manual_receive_installed());
        ds_error=-EAGAIN;luna_packet_downstream_sync();CHECK(!luna_manual_receive_installed());
        ds_error=0;luna_packet_downstream_sync();CHECK(luna_manual_receive_installed());
        CHECK(luna_svc_downstream[0] && !luna_idle_owned[0] && !data_ready);
        frame(bytes,500);CHECK(!luna_gpon_packet_prepare(bytes,64,true,id,&decision));
        CHECK(!luna_gpon_packet_prepare(bytes,64,false,0,&decision));
        CHECK(!luna_packet_requests_alloc(1000));
        unsigned installed=ds_installs;luna_packet_downstream_sync();CHECK(ds_installs==installed);
        /* An endpoint change invalidates the candidate before recompilation. */
        hg1_packet_uni=veip?11:329;
        CHECK(!luna_manual_receive_attributes(id) && !luna_manual_receive_installed());
        hg1_packet_uni=0;
        /* Unresolved ownership is withdrawn, even if hardware cleanup waits. */
        del(kind==2?281:266,1);luna_manual_receive_compile();
        CHECK(!luna_manual_receive.count && !luna_manual_receive_installed());
        ds_error=-EIO;luna_packet_downstream_sync();CHECK(luna_svc_owned[0]&&!luna_svc_ready[0]);
        ds_error=0;luna_packet_downstream_sync();CHECK(!luna_svc_owned[0]);cases++;
    }
    for(unsigned veip=0;veip<2;veip++) {
        u8 locked=1,upstream=1,management[2]={0,7};
        fresh(veip);luna_gpon_packet_enable(false);
        set(268,1,OMCI_ATTR_BIT(3),&upstream,1,OMCI_RC_OK);
        luna_manual_receive_compile();CHECK(!luna_manual_receive.error&&!luna_manual_receive.count);
        luna_packet_downstream_sync();CHECK(!ds_installs);
        fresh(veip);luna_gpon_packet_enable(false);
        set(veip?329:11,veip?OMCI_VEIP_INST:0x101,OMCI_ATTR_BIT(veip?1:5),&locked,1,OMCI_RC_OK);
        luna_manual_receive_compile();CHECK(!luna_manual_receive.count);
        fresh(veip);luna_gpon_packet_enable(false);
        set(268,1,OMCI_ATTR_BIT(1),management,2,OMCI_RC_OK);
        luna_manual_receive_compile();CHECK(luna_manual_receive.error==-EADDRINUSE&&!luna_manual_receive.count);
        luna_packet_downstream_sync();CHECK(!ds_installs);cases++;
    }
    fresh(true);luna_gpon_packet_enable(false);luna_hg1=false;
    luna_manual_receive_compile();CHECK(luna_manual_receive.error==-ENODEV);
    luna_omci.onu=NULL;luna_hg1=true;luna_manual_receive_compile();
    CHECK(luna_manual_receive.error==-ENODEV&&!luna_manual_receive.count);cases++;
}

static void legacy_policy_owners(void)
{
    for(unsigned veip=0;veip<2;veip++) {
        struct omci_packet_decision d,previous;u8 bytes[96];unsigned length;
        fresh(veip);del(171,1);
        legacy_vlan_create(42,veip?11:10,veip?OMCI_VEIP_INST:0x101,2,0xb1f4,1);
        CHECK(luna_packet_compile(requested,64)==1);luna_packet_candidate_withdraw();
        luna_data.armed.gem=500;luna_data.armed.alloc=1000;luna_data.armed.installed=true;
        luna_rx_valid[1]=true;luna_rx_gem[1]=500;CHECK(luna_packet_publish());
        frame(bytes,100);length=64;
        CHECK(luna_gpon_packet_prepare(bytes,length,false,0,&d) && d.flow==1);
        CHECK(d.packet.tags==2 && d.packet.tag[0].tci==0xb1f4 && d.packet.tag[1].tci==100);
        CHECK(luna_gpon_packet_validate(&d) && gpon_packet_write(bytes,&length,sizeof(bytes),&d.packet));
        CHECK(length==68 && bytes[12]==0x81 && bytes[14]==0xb1 && bytes[15]==0xf4);
        CHECK(bytes[16]==0x81 && bytes[18]==0 && bytes[19]==100 && bytes[20]==0x88 && bytes[21]==0x8e);
        CHECK(luna_gpon_packet_prepare(bytes,length,true,500,&d));
        CHECK(d.packet.tags==1 && d.packet.tag[0].tci==100 && luna_gpon_packet_validate(&d));
        CHECK(gpon_packet_write(bytes,&length,sizeof(bytes),&d.packet));
        CHECK(length==64 && bytes[14]==0 && bytes[15]==100 && bytes[16]==0x88 && bytes[17]==0x8e);
        previous=d;
        const u8 changed[]={0,200};set(78,42,OMCI_ATTR_BIT(2),changed,2,OMCI_RC_OK);
        CHECK(luna_packet_compile(requested,64)==1);luna_packet_candidate_withdraw();
        CHECK(!luna_gpon_packet_validate(&previous));CHECK(luna_packet_publish());
        CHECK(luna_gpon_packet_prepare(bytes,length,false,0,&d) && d.packet.tag[0].tci==200);
        /* A conflicting operation withdraws this route without authorizing
         * a stale decision prepared from the previous immutable snapshot. */
        evto(1,veip?10:2,veip?OMCI_VEIP_INST:0x101);
        CHECK(!luna_packet_compile(requested,64));luna_packet_candidate_withdraw();
        CHECK(!luna_gpon_packet_validate(&d) && !luna_packet_publish());
        del(171,1);del(78,42);
        CHECK(luna_packet_compile(requested,64)==1);luna_packet_candidate_withdraw();CHECK(luna_packet_publish());
        CHECK(luna_gpon_packet_prepare(bytes,length,false,0,&d) && d.packet.tags==1 && d.packet.tag[0].tci==100);
        cases++;
    }
}

static void manual_receive_bounds(void)
{
    struct omci_service_route route={.uni_class=329,.uni_inst=0x101,.direction=2};
    fresh(true);luna_gpon_packet_enable(false);
    memset(&luna_manual_receive,0,sizeof(luna_manual_receive));
    luna_manual_receive.uni_class=329;
    for(unsigned i=0;i<OMCI_POLICY_ROUTES;i++) {
        route.gem_port=100+i;
        CHECK(!luna_manual_receive_route(NULL,&route));
    }
    CHECK(luna_manual_receive.count==OMCI_POLICY_ROUTES);
    route.gem_port=100;route.flags=OMCI_SERVICE_MULTICAST;
    CHECK(!luna_manual_receive_route(NULL,&route));
    CHECK(luna_manual_receive.count==OMCI_POLICY_ROUTES);
    CHECK(luna_manual_receive_attributes(100)==3);
    route.gem_port=100+OMCI_POLICY_ROUTES;
    CHECK(luna_manual_receive_route(NULL,&route)==-ENOSPC);
    CHECK(luna_manual_receive.count==OMCI_POLICY_ROUTES);
    route.uni_inst++;CHECK(luna_manual_receive_route(NULL,&route)==-ENOTUNIQ);
    route.uni_inst--;route.flags=OMCI_SERVICE_LOCKED;
    CHECK(!luna_manual_receive_route(NULL,&route)&&luna_manual_receive.count==OMCI_POLICY_ROUTES);
    cases++;
}

static void mixed_endpoint_baseline(void)
{
    const u16 pbit_branches[8] = {2,2,2,2,2,2,2,2};

    fresh(true);
    bridge(2);
    ctp(2,600,0x8001,3);
    iw(266,2,2,1,2);
    port(3,2,5,2);
    port(4,2,1,0x101);
    filter(1,100,0x10);
    filter(3,200,0x10);
    CHECK(!walk(64) && route_count == 2);
    CHECK(omci_vlan_services(&onu,7,GPON_MCAST_GEM,requested,64) == 2);
    CHECK(requested[0].vid == 100 && requested[0].gem_port == 500);
    CHECK(requested[1].vid == 200 && requested[1].gem_port == 600);

    luna_gpon_packet_enable(false);
    luna_manual_receive_compile();
    CHECK(luna_manual_receive_attributes(500) == 2 && !luna_manual_receive_attributes(600));
    hg1_packet_uni = 11;
    luna_manual_receive_compile();
    CHECK(!luna_manual_receive_attributes(500) && luna_manual_receive_attributes(600) == 2);

    /* The typed graph can also resolve a filter on a bridge's mapper port.
     * The direct-IW compatibility selector cannot derive the same route. */
    del(266,2);
    del(47,3);
    mapper(2,0xffff,0,pbit_branches);
    iw(266,2,2,5,2);
    port(3,2,3,2);
    CHECK(!walk(64) && route_count == 2);
    CHECK(omci_vlan_services(&onu,7,GPON_MCAST_GEM,requested,64) == 1);
    CHECK(requested[0].vid == 100 && requested[0].gem_port == 500);
    luna_manual_receive_compile();
    CHECK(luna_manual_receive_attributes(600) == 2);
    cases++;
}

static void mixed_endpoint_wire(void)
{
    const u16 branches[8] = {2,2,2,2,2,2,2,2};
    struct kernel_param parameter={.arg=&hg1_packet_uni};
    struct omci_packet_decision decision;
    u8 bytes[64];

    fresh(true);
    del(171,1);
    bridge(2);
    ctp(2,600,0x8001,3);
    mapper(2,0xffff,0,branches);
    iw(266,2,2,5,2);
    port(3,2,3,2);
    port(4,2,1,0x101);
    filter(1,100,0x10);
    filter(3,200,0x10);
    luna_gpon_packet_enable(false);
    CHECK(!hg1_packet_uni_set("65535",&parameter) && luna_gpon_packet_wire_mode());
    CHECK(luna_packet_compile(requested,64)==2);
    CHECK(luna_packet_endpoints.ethernet_present && luna_packet_endpoints.veip_present);
    CHECK(luna_packet_downstream_attributes(500)==2 && luna_packet_downstream_attributes(600)==2);
    CHECK(!luna_packet_publish());

    luna_data.armed.gem=500;luna_data.armed.alloc=1000;luna_data.armed.installed=true;
    luna_rx_valid[1]=true;luna_rx_gem[1]=500;
    luna_svc_owned[0]=true;luna_svc_ready[0]=true;luna_svc_gem[0]=600;luna_svc_tcont[0]=8;
    luna_idle_owned[0]=true;luna_idle_ready[0]=true;luna_idle_alloc[0]=1000;
    luna_rx_valid[4]=true;luna_rx_gem[4]=600;
    CHECK(luna_packet_publish());
    frame(bytes,100);
    CHECK(luna_gpon_packet_prepare(bytes,64,false,0,&decision) && decision.wire && decision.flow==1);
    CHECK(luna_gpon_packet_validate(&decision) && decision.packet.tag[0].tci==100);
    frame(bytes,200);
    CHECK(luna_gpon_packet_prepare(bytes,64,false,0,&decision) && decision.wire && decision.flow==4);
    CHECK(luna_gpon_packet_prepare(bytes,64,true,600,&decision) && decision.flow==4 && decision.wire);
    CHECK(!luna_gpon_packet_prepare(bytes,64,true,7,&decision));
    luna_packet_withdraw_flow(4);
    CHECK(!luna_gpon_packet_validate(&decision));
    CHECK(!luna_gpon_packet_prepare(bytes,64,false,0,&decision));
    CHECK(luna_gpon_packet_prepare(bytes,64,true,500,&decision) && decision.flow==1);
    CHECK(!hg1_packet_uni_set("11",&parameter));
    CHECK(!luna_gpon_packet_validate(&decision) && !luna_gpon_packet_wire_mode());
    cases++;
}

static void filter_create_limits(void)
{
    const u16 operation = OMCI_ATTR_BIT(2), count = OMCI_ATTR_BIT(3);
    u8 body[26] = {0}, mds = onu.mds;

    /* Baseline frames are padded. Exercise missing SBC octets at the storage boundary. */
    CHECK(gpon_vlan_filter_sbc_invalid(NULL, 26) == 0xe000);
    CHECK(gpon_vlan_filter_sbc_invalid(body, 23) == 0xe000);
    CHECK(gpon_vlan_filter_sbc_invalid(body, 24) == (operation | count));
    CHECK(gpon_vlan_filter_sbc_invalid(body, 25) == count);
    body[24] = 0x22;
    CHECK(gpon_vlan_filter_sbc_invalid(body, 25) == (operation | count));
    create_result(84, 90, body, sizeof(body), OMCI_RC_PARAM_ERROR);
    CHECK(be16(response + 9) == operation);
    body[25] = 13;
    create_result(84, 90, body, sizeof(body), OMCI_RC_PARAM_ERROR);
    CHECK(be16(response + 9) == (operation | count));
    body[24] = 0x21;
    create_result(84, 90, body, sizeof(body), OMCI_RC_PARAM_ERROR);
    CHECK(be16(response + 9) == count);
    CHECK(!omci_inst_exists(&onu, 84, 90) && onu.mds == mds);
    CHECK(!omci_store_create(&onu, 84, 90, body, sizeof(body)));
    CHECK(!omci_store_create(&onu, 84, 90, body, sizeof(body) - 1));
    CHECK(!omci_inst_exists(&onu, 84, 90));
    body[25] = 12;
    create(84, 90, body, sizeof(body));
    get(84, 90, operation | count);
    CHECK(response[11] == 0x21 && response[12] == 12);
    del(84, 90);
    memset(body, 0, sizeof(body));
    create(84, 90, body, sizeof(body));
    get(84, 90, operation | count);
    CHECK(response[11] == 0 && response[12] == 0);
    del(84, 90);
}

static void filter_reject_set(u16 inst)
{
    const u16 list = OMCI_ATTR_BIT(1), operation = OMCI_ATTR_BIT(2), count = OMCI_ATTR_BIT(3);
    u8 original[24], changed[26] = {0}, mds = onu.mds;

    get(84, inst, list);
    memcpy(original, response + 11, sizeof(original));
    changed[24] = 0x22;
    changed[25] = 13;
    set(84, inst, operation, changed + 24, 1, OMCI_RC_ATTR_FAILED);
    CHECK(be16(response + 9) == 0 && be16(response + 11) == operation);
    set(84, inst, count, changed + 25, 1, OMCI_RC_ATTR_FAILED);
    CHECK(be16(response + 9) == 0 && be16(response + 11) == count);

    /* Only the count is invalid. All three requested attributes stay unapplied,
     * so the failed mask includes the otherwise valid list and operation. */
    changed[24] = 0;
    set(84, inst, list | operation | count, changed, sizeof(changed), OMCI_RC_ATTR_FAILED);
    CHECK(be16(response + 9) == 0 && be16(response + 11) == (list | operation | count));
    get(84, inst, list);
    CHECK(!memcmp(original, response + 11, sizeof(original)));
    get(84, inst, operation | count);
    CHECK(response[11] == 0x10 && response[12] == 1 && onu.mds == mds);
}

static void filter_create_attached(void)
{
    struct omci_packet_decision decision;
    const u16 local_tci = (5u << 13) | 100, network_tci = (5u << 13) | 500;
    u8 body[26] = {0}, bytes[64];

    /* Replace the old VID-only filter with a full-TCI allow-list on the ANI
     * bridge port. Only the twelfth entry matches. No Set follows Create. */
    del(84, 1);
    omci_put_be16(body + 22, network_tci);
    body[24] = 0x21;
    body[25] = 12;
    create(84, 1, body, sizeof(body));
    CHECK(luna_packet_compile(requested, 64) == 2 && luna_packet_publish());
    frame(bytes, 100);
    CHECK(!luna_gpon_packet_prepare(bytes, 64, false, 0, &decision));
    frame(bytes, 500);
    CHECK(!luna_gpon_packet_prepare(bytes, 64, true, 500, &decision));
    frame(bytes, local_tci);
    CHECK(luna_gpon_packet_prepare(bytes, 64, false, 0, &decision) &&
          decision.flow == 1 && decision.packet.tag[0].tci == network_tci);
    frame(bytes, network_tci);
    CHECK(luna_gpon_packet_prepare(bytes, 64, true, 500, &decision) &&
          decision.flow == 1 && decision.packet.tag[0].tci == local_tci);
    frame(bytes, 600);
    CHECK(luna_gpon_packet_prepare(bytes, 64, true, 600, &decision) &&
          decision.flow == 4 && decision.packet.tag[0].tci == 200);
}

static void filter_last_entry(void)
{
    const u16 list = OMCI_ATTR_BIT(1), operation = OMCI_ATTR_BIT(2), count = OMCI_ATTR_BIT(3);
    struct omci_packet_decision decision;
    u8 values[24] = {0}, bytes[64], value = 0;

    /* VEIP has an empty allow-list. Its independent PPTP route stays active. */
    set(84, 1, count, &value, 1, OMCI_RC_OK);
    CHECK(luna_packet_compile(requested, 64) == 2 && luna_packet_publish());
    frame(bytes, 100);
    CHECK(!luna_gpon_packet_prepare(bytes, 64, false, 0, &decision));
    frame(bytes, 200);
    CHECK(luna_gpon_packet_prepare(bytes, 64, false, 0, &decision) && decision.flow == 4);

    /* The list, forward operation and count may be changed independently. */
    omci_put_be16(values + 22, 500);
    set(84, 1, list, values, sizeof(values), OMCI_RC_OK);
    value = 0x21;
    set(84, 1, operation, &value, 1, OMCI_RC_OK);
    value = 12;
    set(84, 1, count, &value, 1, OMCI_RC_OK);
    get(84, 1, list);
    CHECK(!memcmp(response + 11, values, sizeof(values)));
    get(84, 1, operation | count);
    CHECK(response[11] == 0x21 && response[12] == 12);
    CHECK(luna_packet_compile(requested, 64) == 2 && luna_packet_publish());
    frame(bytes, 100);
    CHECK(luna_gpon_packet_prepare(bytes, 64, false, 0, &decision) &&
          decision.flow == 1 && decision.packet.tag[0].tci == 500);
    frame(bytes, 500);
    CHECK(luna_gpon_packet_prepare(bytes, 64, true, 500, &decision) &&
          decision.flow == 1 && decision.packet.tag[0].tci == 100);
}

static void filter_fake_ok(void)
{
    const u16 cls = OMCI_ME_VLAN_TAG_FILTER, count = OMCI_ATTR_BIT(3);
    struct omci_packet_decision veip, pptp;
    u8 bytes[64], mds = onu.mds;
    unsigned int replies = onu.fake_ok_replies;

    frame(bytes, 100);
    CHECK(luna_gpon_packet_prepare(bytes, 64, false, 0, &veip));
    frame(bytes, 600);
    CHECK(luna_gpon_packet_prepare(bytes, 64, true, 600, &pptp));
    CHECK(omci_id_set_str(&onu.id, OMCI_ID_FAKE_OK, "1"));
    message(OMCI_MT_CREATE, cls, 90);
    request[8 + 24] = 0x22;
    exchange();
    CHECK(response[8] == OMCI_RC_OK && !be16(response + 9));
    CHECK(accepted.kind == OMCI_ACCEPT_NONE && !omci_inst_exists(&onu, cls, 90));

    message(OMCI_MT_SET, cls, 1);
    omci_put_be16(request + 8, count);
    request[10] = 13;
    exchange();
    CHECK(response[8] == OMCI_RC_OK && !be16(response + 9) && !be16(response + 11));
    CHECK(accepted.kind == OMCI_ACCEPT_NONE && onu.mds == mds);
    exchange();
    CHECK(response[8] == OMCI_RC_OK && accepted.kind == OMCI_ACCEPT_NONE);
    CHECK(onu.fake_ok_replies == replies + 2 && onu.mds == mds);
    get(cls, 1, count);
    CHECK(response[11] == 1);
    CHECK(luna_packet_compile(requested, 64) == 2 && luna_packet_publish());
    CHECK(luna_gpon_packet_validate(&veip) && luna_gpon_packet_validate(&pptp));
    CHECK(veip.packet.tag[0].tci == 500 && pptp.packet.tag[0].tci == 200);
    CHECK(omci_id_set_str(&onu.id, OMCI_ID_FAKE_OK, "0"));
}

static void filter_profile_lifetime(void)
{
    static union {
        struct gpon_mib_profile profile;
        u8 bytes[sizeof(struct gpon_mib_profile) + 1];
    } local;
    struct gpon_mib_profile *profile = &local.profile;
    const u16 cls = OMCI_ME_VLAN_TAG_FILTER, count = OMCI_ATTR_BIT(3);
    const u8 serial[8] = "TEST0000";
    u8 native[26] = {0};

    fresh(true);
    /* Reproduce the old store with an invalid count. A fresh MIB drops it. */
    native[25] = 13;
    CHECK(omci_store_put(&onu, cls, 1, native, sizeof(native)));
    CHECK(!luna_packet_compile(requested, 64) && luna_packet_error == -EOPNOTSUPP);
    profile->version = GPON_MIB_ABI_VERSION;
    profile->count = 1;
    profile->data_size = 1;
    profile->rules[0] = (struct gpon_mib_rule){
        .class_id = cls, .instance = 1, .attribute = 3, .action = GPON_MIB_VALUE, .length = 1
    };
    profile->data[0] = 13;
    CHECK(omci_mib_profile_valid(profile, sizeof(*profile) + 1));
    onu.mib_profile = profile;
    omci_onu_reinit(&onu, serial, 0);
    CHECK(!omci_store_find(&onu, cls, 1) && onu.mib_profile == profile);

    /* An attribute-only override can be reported again once the OLT creates
     * a native instance. The native filter still uses its provisioned count. */
    CHECK(!omci_inst_exists(&onu, cls, 1));
    bridge(1);
    ctp(1, 500, 0x8001, 3);
    iw(266, 1, 1, 1, 1);
    port(1, 1, 5, 1);
    port(2, 1, 11, OMCI_VEIP_INST);
    filter(1, 500, 0x10);
    get(cls, 1, count);
    CHECK(response[11] == 13);
    CHECK(omci_store_find(&onu, cls, 1)->body[25] == 1);
    policy_build();
    CHECK(policy.filters == 1 && policy.filter[0].filter.n == 1);
    onu.mib_profile = NULL;
    get(cls, 1, count);
    CHECK(response[11] == 1);
}

static void mixed_endpoint_routed(void)
{
    const u16 branches[8] = {2,2,2,2,2,2,2,2};
    struct kernel_param parameter = {.arg=&hg1_packet_uni};
    struct gpon_ext_vlan_row eth_rule = {
        .f_out_pri=15,.f_in_pri=8,.f_out_vid=4096,.f_in_vid=200,
        .t_remove=1,.t_out_pri=15,.t_in_pri=8,.t_in_vid=600,.t_in_tpid=4
    };
    struct omci_packet_decision decision;
    u8 mode = 5, bytes[64];

    fresh(true);
    filter(1,500,0x10);
    bridge(2);
    ctp(2,600,0x8001,3);
    mapper(2,0xffff,0,branches);
    iw(266,2,2,5,2);
    port(3,2,3,2);
    port(4,2,1,0x101);
    evto(2,2,0x101);
    evto_rule(2,&eth_rule);
    set(171,2,OMCI_ATTR_BIT(5),&mode,1,OMCI_RC_OK);
    filter(3,600,0x10);

    CHECK(!hg1_packet_uni_set("65535",&parameter) && !luna_gpon_packet_wire_mode());
    CHECK(luna_packet_compile(requested,64)==2);
    CHECK(luna_packet_downstream_attributes(500)==2 && luna_packet_downstream_attributes(600)==2);
    luna_data.armed.gem=500;luna_data.armed.alloc=1000;luna_data.armed.installed=true;
    luna_rx_valid[1]=true;luna_rx_gem[1]=500;
    luna_svc_owned[0]=luna_svc_ready[0]=true;luna_svc_gem[0]=600;luna_svc_tcont[0]=8;
    luna_idle_owned[0]=luna_idle_ready[0]=true;luna_idle_alloc[0]=1000;
    luna_rx_valid[4]=true;luna_rx_gem[4]=600;
    CHECK(luna_packet_publish());
    filter_create_limits();
    filter_reject_set(1);
    filter_reject_set(3);
    CHECK(luna_packet_compile(requested, 64) == 2 && luna_packet_publish());
    frame(bytes,100);
    CHECK(luna_gpon_packet_prepare(bytes,64,false,0,&decision) && decision.flow==1 &&
          !decision.wire && decision.packet.tag[0].tci==500);
    frame(bytes,200);
    CHECK(luna_gpon_packet_prepare(bytes,64,false,0,&decision) && decision.flow==4 &&
          !decision.wire && decision.packet.tag[0].tci==600);
    frame(bytes,500);
    CHECK(luna_gpon_packet_prepare(bytes,64,true,500,&decision) && decision.flow==1 &&
          !decision.wire && decision.packet.tag[0].tci==100);
    frame(bytes,600);
    CHECK(luna_gpon_packet_prepare(bytes,64,true,600,&decision) && decision.flow==4 &&
          !decision.wire && decision.packet.tag[0].tci==200);
    CHECK(!luna_gpon_packet_prepare(bytes,64,true,500,&decision));

    filter_fake_ok();
    filter_create_attached();
    filter_last_entry();

    /* Both endpoints now accept local VLAN 100 with different treatments.
     * Withdrawing one GEM must not send the ambiguous packet to the other. */
    del(171,2);
    evto(2,2,0x101);
    eth_rule.f_in_vid=100;
    evto_rule(2,&eth_rule);
    set(171,2,OMCI_ATTR_BIT(5),&mode,1,OMCI_RC_OK);
    CHECK(luna_packet_compile(requested,64)==2);
    luna_packet_candidate_withdraw();
    CHECK(!luna_gpon_packet_validate(&decision));
    CHECK(luna_packet_publish());
    frame(bytes,100);
    CHECK(omci_runtime_prepare(&luna_packet_runtime,bytes,64,false,0,&decision)==OMCI_POLICY_AMBIGUOUS);
    luna_packet_withdraw_flow(4);
    CHECK(omci_runtime_prepare(&luna_packet_runtime,bytes,64,false,0,&decision)==OMCI_POLICY_AMBIGUOUS);
    CHECK(!hg1_packet_uni_set("329",&parameter));
    CHECK(luna_packet_compile(requested,64)==1 && luna_packet_publish());
    CHECK(luna_gpon_packet_prepare(bytes,64,false,0,&decision) && decision.flow==1 &&
          decision.packet.tag[0].tci==500);
    cases++;
}

int main(void)
{
    manual_receive_bounds();manual_receive_cases();mixed_endpoint_baseline();mixed_endpoint_wire();mixed_endpoint_routed();
    filter_profile_lifetime();
    direction_snapshot();
    downstream_policy();owner_cases();endpoint_cases();ambiguous_resources();reserved_gems();allocation_authority();legacy_policy_owners();
    puts("Production OMCI packet adapter: PASS; assertions / scenarios:");
    number(checks);number(cases);return 0;
}
