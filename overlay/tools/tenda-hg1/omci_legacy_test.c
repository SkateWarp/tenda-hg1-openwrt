/* SPDX-License-Identifier: GPL-2.0-only */
/* Baseline OMCI exchanges through the production MIB, policy compiler and
 * packet executor. Addresses and identities are synthetic lab values. */
#define main unused_model_main
#include "omci_service_test.c"
#undef main

static unsigned cases;

static void association_positions(void)
{
    const unsigned stage[]={OMCI_SERVICE_UNI,OMCI_SERVICE_UNI_BRIDGE,OMCI_SERVICE_ANI_BRIDGE,OMCI_SERVICE_IW};
    for(unsigned veip=0;veip<2;veip++)for(unsigned i=0;i<4;i++) {
        const u8 association[]={veip?11:10,3,3,5};
        const u16 target[]={veip?OMCI_VEIP_INST:0x101,2,1,1};
        struct omci_policy_query q={.endpoints={.ethernet=target[0],.veip=target[0],.ethernet_present=!veip,.veip_present=veip}};
        struct omci_policy_choice choice;
        simple(veip);legacy_vlan_create(42,association[i],target[i],2,0xb1f4,1);
        /* Unrelated entities do not affect this path, even while their
         * configuration is incomplete or unsupported. */
        legacy_vlan_create(43,11,0x777,0,0xffff,0);
        omci_store_find(&onu,78,43)->body[0]=255;
        policy_build();CHECK(policy.routes==1 && policy.legacy_programs==1 && !policy.programs);
        CHECK(policy.route[0].legacy_mask==(1u<<stage[i]) && !policy.route[0].blocked);
        CHECK(policy.legacy[0].inst==42 && policy.legacy[0].tci==0xb1f4);
        struct gpon_vlan_packet p=ethernet(0x3029),input=p;
        CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
        CHECK(choice.packet.tags==2 && choice.packet.tag[0].tci==0xb1f4);
        CHECK(choice.packet.tag[1].tci==0x3029 && !memcmp(&p,&input,sizeof(p)));
        p=choice.packet;q.downstream=true;q.gem=500;
        CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
        CHECK(choice.packet.tags==1 && choice.packet.tag[0].tci==0x3029);
        cases++;
    }
    /* Association zero is implicit PPTP, not VEIP; its pointer is unused. */
    simple(false);legacy_vlan_create(0x101,0,0x102,1,500,0);policy_build();
    CHECK(policy.route[0].legacy_mask==1 && !policy.route[0].blocked);
    simple(true);legacy_vlan_create(OMCI_VEIP_INST,0,0x101,1,500,0);policy_build();
    CHECK(!policy.legacy_programs && !policy.route[0].legacy_mask && !policy.route[0].blocked);
    /* Explicit host and unrelated UNI types cannot alias matching IDs. */
    const u8 unrelated[]={1,4,7,9,12,13};
    for(unsigned i=0;i<sizeof(unrelated);i++) {
        simple(false);legacy_vlan_create(42,unrelated[i],0x101,1,500,0);policy_build();
        CHECK(!policy.legacy_programs && !policy.route[0].blocked);cases++;
    }
    /* A multicast IW and a unicast IW with the same ID stay distinct. */
    reset();bridge(0);ctp(0,3000,0,2);iw(281,0,0,0,0);
    port(0,0,6,0);port(1,0,11,OMCI_VEIP_INST);
    legacy_vlan_create(0,5,0,2,100,1);policy_build();CHECK(!policy.legacy_programs);
    legacy_vlan_create(1,6,0,2,200,1);policy_build();
    CHECK(policy.routes==1 && policy.legacy_programs==1 && policy.legacy[0].inst==1);
    CHECK(policy.route[0].legacy_mask==(1u<<OMCI_SERVICE_IW));cases++;
}

static void filter_and_mapper_order(void)
{
    struct omci_policy_query q={.endpoints={.veip=OMCI_VEIP_INST,.veip_present=true}};
    struct omci_policy_choice choice;
    simple(true);legacy_vlan_create(1,11,OMCI_VEIP_INST,2,100,1);
    legacy_vlan_create(2,5,1,2,500,1);filter(1,100,0x10);policy_build();
    struct gpon_vlan_packet p=ethernet(75);
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    CHECK(choice.packet.tags==3 && choice.packet.tag[0].tci==500 && choice.packet.tag[1].tci==100);
    p=choice.packet;q.downstream=true;q.gem=500;
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    CHECK(choice.packet.tags==1 && choice.packet.tag[0].tci==75);
    /* The filter is between bridge operations in both directions. */
    u8 value[24]={1,244};set(84,1,OMCI_ATTR_BIT(1),value,24,OMCI_RC_OK);policy_build();
    struct gpon_vlan_packet before=p;
    CHECK(omci_policy_route_run(&policy,0,true,&p)==GPON_PACKET_DISCARD);
    CHECK(!memcmp(&p,&before,sizeof(p)));cases++;

    const u16 branch[8]={1,0xffff,0xffff,2,0xffff,0xffff,0xffff,0xffff};
    reset();mapper(1,OMCI_VEIP_INST,7,branch);ctp(1,500,0x8001,3);ctp(2,400,0x8001,3);
    iw(266,1,1,5,1);iw(266,2,2,5,1);legacy_vlan_create(3,2,1,1,3u<<13|500,0);policy_build();
    CHECK(policy.routes==2 && policy.legacy_programs==1 && policy.mappers==1);
    p=ethernet(100);q.downstream=false;
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    CHECK(policy.route[choice.route].path.gem_port==400 && choice.packet.tag[0].tci==(3u<<13|500));cases++;

    /* Different attachment positions can combine legacy and extended rules. */
    struct gpon_ext_vlan_row row={.f_out_pri=15,.f_in_pri=8,.f_in_vid=100,.f_out_vid=4096,
        .t_remove=1,.t_out_pri=15,.t_in_pri=8,.t_in_vid=500,.t_in_tpid=4};
    simple(true);legacy_vlan_create(1,11,OMCI_VEIP_INST,1,100,1);evto(2,5,1);evto_rule(2,&row);
    u8 mode=2;set(171,2,OMCI_ATTR_BIT(5),&mode,1,OMCI_RC_OK);policy_build();
    CHECK(policy.programs==1 && policy.legacy_programs==1 && !policy.route[0].blocked);
    p=ethernet(75);CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    CHECK(choice.packet.tags==1 && choice.packet.tag[0].tci==500);
    p=choice.packet;q.downstream=true;q.gem=500;
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD && !choice.packet.tags);cases++;
}

static void conflicts_and_updates(void)
{
    struct omci_policy_query q={.endpoints={.ethernet=0x101,.ethernet_present=true}};
    struct omci_policy_choice choice;
    simple(false);port(3,1,1,0x102);
    legacy_vlan_create(0x101,0,0,1,100,0);legacy_vlan_create(42,10,0x101,1,200,0);policy_build();
    CHECK(policy.routes==2 && policy.route[0].blocked==OMCI_POLICY_TAG_CONFLICT && !policy.route[1].blocked);
    struct gpon_vlan_packet p=ethernet(75);
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_DISCARD);
    q.endpoints.ethernet=0x102;CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    del(78,42);evto(42,2,0x101);policy_build();
    CHECK(policy.route[0].blocked==OMCI_POLICY_TAG_CONFLICT && !policy.route[1].blocked);
    del(171,42);policy_build();CHECK(!policy.route[0].blocked);
    /* Existing published snapshots remain immutable across Set and Delete. */
    q.endpoints.ethernet=0x101;policy_before=policy;
    const u8 tci[]={0xb1,0xf4};set(78,0x101,OMCI_ATTR_BIT(2),tci,2,OMCI_RC_OK);
    get(78,0x101,OMCI_ATTR_BIT(2));CHECK(be16(response+11)==0xb1f4);
    CHECK(!memcmp(&policy,&policy_before,sizeof(policy)));
    policy_build();CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    CHECK(choice.packet.tag[0].tci==0xb1f4);
    del(78,0x101);policy_build();CHECK(!policy.legacy_programs);
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD && choice.packet.tag[0].tci==75);cases++;

    /* An implicit ID shared by a PPTP and IP host is ambiguous. */
    simple(false);const u8 host[]={1,1},mac[]={0};
    CHECK(omci_onu_declare_ip_hosts_be(&onu,host,2,mac,1,NULL)==OMCI_UNI_DECL_OK);
    legacy_vlan_create(0x101,0,0,1,100,0);policy_build();
    CHECK(policy.route[0].blocked==OMCI_POLICY_TAG_CONFLICT);
    const u8 association=10;set(78,0x101,OMCI_ATTR_BIT(4),&association,1,OMCI_RC_OK);
    set(78,0x101,OMCI_ATTR_BIT(5),host,2,OMCI_RC_OK);policy_build();CHECK(!policy.route[0].blocked);cases++;
}

static void errors_and_capacity(void)
{
    simple(true);legacy_vlan_create(0,11,OMCI_VEIP_INST,0,100,0);
    struct omci_me_inst *e=omci_store_find(&onu,78,0);
    e->body[0]=3;
    CHECK(omci_service_policy_build(&onu,&policy)==-EOPNOTSUPP && !policy.ready);
    e->body[0]=0;e->body[3]=2;
    CHECK(omci_service_policy_build(&onu,&policy)==-EOPNOTSUPP && !policy.ready);
    e->body[3]=0;
    u8 value=0;set(78,0,OMCI_ATTR_BIT(1),&value,1,OMCI_RC_OK);
    set(78,0,OMCI_ATTR_BIT(3),&value,1,OMCI_RC_OK);policy_build();
    /* Detect malformed stored records without reading their absent fields. */
    for(unsigned n=0;n<7;n++) {e->blen=n;CHECK(omci_service_policy_build(&onu,&policy)==-EINVAL && !policy.ready);}
    e->blen=7;policy_build();cases++;
    reset();bridge(1);ctp(1,500,0x8001,3);iw(266,1,1,1,1);port(1,1,5,1);
    for(unsigned i=0;i<OMCI_POLICY_LEGACY_PROGRAMS+1;i++) {
        port(100+i,1,11,OMCI_VEIP_INST);legacy_vlan_create(200+i,3,100+i,1,100+i,1);
    }
    CHECK(omci_service_policy_build(&onu,&policy)==-ENOSPC && !policy.ready);
    CHECK(policy.legacy_programs==OMCI_POLICY_LEGACY_PROGRAMS && policy.routes==OMCI_POLICY_LEGACY_PROGRAMS);cases++;
    /* A corrupted snapshot cannot supply out-of-bounds packet programs. */
    simple(true);legacy_vlan_create(0,11,OMCI_VEIP_INST,1,100,1);policy_build();
    struct gpon_vlan_packet p=ethernet(75),before=p;
    policy.route[0].legacy[0]=OMCI_POLICY_LEGACY_PROGRAMS;
    CHECK(omci_policy_route_run(&policy,0,false,&p)==GPON_PACKET_INVALID);
    CHECK(!memcmp(&p,&before,sizeof(p)));cases++;
}

static void wire_validation(void)
{
    u8 b[7]={0,1,244,0,11,OMCI_VEIP_INST>>8,(u8)OMCI_VEIP_INST};
    reset();
    /* Invalid Create values name their execution bits and allocate nothing. */
    for(unsigned attr=1;attr<=4;attr++) {
        if(attr==2)continue;
        unsigned off=attr==1?0:attr==3?3:4;
        u8 original=b[off];
        for(unsigned value=0;value<256;value++) {
            if((attr==1 && value<=2) || (attr==3 && value<=1) ||
               (attr==4 && value<=13 && value!=8))continue;
            b[off]=value;u8 mds=onu.mds;
            create_result(78,77,b,7,OMCI_RC_PARAM_ERROR);
            CHECK(be16(response+9)==OMCI_ATTR_BIT(attr) && onu.mds==mds);
            CHECK(!omci_store_find(&onu,78,77));
            CHECK(!omci_store_create(&onu,78,77,b,7));cases++;
        }
        b[off]=original;
    }
    b[0]=3;b[3]=2;b[4]=8;create_result(78,77,b,7,OMCI_RC_PARAM_ERROR);
    CHECK(be16(response+9)==(OMCI_ATTR_BIT(1)|OMCI_ATTR_BIT(3)|OMCI_ATTR_BIT(4)));
    b[0]=0;b[3]=0;b[4]=11;create(78,77,b,7);
    u8 before[7];memcpy(before,omci_store_find(&onu,78,77)->body,7);
    /* A valid TCI in a rejected mixed Set must not partly take effect. */
    const u8 mixed[]={3,0xb1,0xf4};u8 mds=onu.mds;
    set(78,77,OMCI_ATTR_BIT(1)|OMCI_ATTR_BIT(2),mixed,3,OMCI_RC_ATTR_FAILED);
    CHECK(be16(response+9)==0 && be16(response+11)==(OMCI_ATTR_BIT(1)|OMCI_ATTR_BIT(2)));
    CHECK(onu.mds==mds && !memcmp(before,omci_store_find(&onu,78,77)->body,7));
    for(unsigned attr=1;attr<=4;attr++) {
        if(attr==2)continue;
        for(unsigned value=0;value<256;value++) {
            const u8 v=value;
            bool valid=attr==1?value<=2:attr==3?value<=1:value<=13&&value!=8;
            set(78,77,OMCI_ATTR_BIT(attr),&v,1,valid?OMCI_RC_OK:OMCI_RC_ATTR_FAILED);
            if(!valid)CHECK(be16(response+9)==0 && be16(response+11)==OMCI_ATTR_BIT(attr));
        }
    }
    /* Optional implicit association may be omitted by a direct creator. */
    CHECK(!gpon_legacy_vlan_sbc_invalid(b,4));
    CHECK(omci_store_create(&onu,78,0x101,b,4));
    CHECK(omci_store_find(&onu,78,0x101)->body[4]==0);
    CHECK(gpon_legacy_vlan_sbc_invalid(NULL,7)==0xe000);
    CHECK(gpon_legacy_vlan_sbc_invalid(b,3)==0xe000);
    CHECK(gpon_legacy_vlan_sbc_invalid(b,5)==OMCI_ATTR_BIT(5));
    CHECK(gpon_legacy_vlan_sbc_invalid(b,6)==OMCI_ATTR_BIT(5));cases++;
}

int main(void)
{
    association_positions();filter_and_mapper_order();conflicts_and_updates();errors_and_capacity();wire_validation();
#ifndef __mips__
    simple(true);legacy_vlan_create(42,11,OMCI_VEIP_INST,2,0xb1f4,1);
    luna_omci.onu=&onu;diagnostic();
#endif
    puts("Production OMCI legacy VLAN: PASS; assertions / exchanges / scenarios / policy bytes:");
    number(checks);number(exchanges);number(cases);number(sizeof(struct omci_service_policy));return 0;
}
