/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual OMCI parser, attribute store and typed service graph. No MMIO. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "gpon_omci_me.h"
#include "gpon_omci_mib.h"
#include "gpon_omci_service.h"
#include "gpon_omci_policy.h"
#include "gpon_omci_runtime.h"

static struct omci_onu onu;
static struct omci_pool_attr pool_before[OMCI_POOL_MAX];
static u8 request[OMCI_LEN], response[OMCI_LEN];
static struct omci_accepted accepted;
static u16 tid = 0x100;
static unsigned int checks, exchanges;
static void number(unsigned n);
#define CHECK(x) do { checks++; assert(x); } while (0)
static u16 be16(const u8 *p) { return (u16)p[0] << 8 | p[1]; }

static void message(u8 type, u16 cls, u16 inst)
{
    memset(request, 0, sizeof(request));
    omci_put_be16(request, ++tid); request[2] = 0x40 | type; request[3] = 0x0a;
    omci_put_be16(request + 4, cls); omci_put_be16(request + 6, inst);
}
#ifndef SERVICE_TEST_INPUT
#define SERVICE_TEST_INPUT omci_onu_input_ex
#endif

static void exchange(void)
{
    omci_finalize(request);
    CHECK(SERVICE_TEST_INPUT(&onu, request, OMCI_LEN, response, &accepted) == OMCI_LEN);
    exchanges++;
    CHECK(omci_mic_ok(response, OMCI_LEN));
    CHECK(!memcmp(request, response, 2));
    CHECK(response[2] == ((request[2] & 0x1f) | 0x20));
    CHECK(!memcmp(request + 3, response + 3, 5));
}
static void reset(void)
{
    const u16 uni[] = {0x101, 0x102};
    const u8 types[] = {3, 3}, caps[] = {1, 1};
    omci_mib_upload_clear(&onu);
    omci_onu_init(&onu, (const u8 *)"TEST0000", 0);
    CHECK(omci_onu_declare_unis(&onu, uni, types, 2, uni, caps, 2));
    CHECK(omci_inst_exists(&onu, OMCI_ME_VEIP, OMCI_VEIP_INST));
}
static void create_result(u16 cls, u16 inst, const u8 *body, unsigned n, u8 rc)
{
    CHECK(n <= 32);
    message(OMCI_MT_CREATE, cls, inst);
    if (n) memcpy(request + 8, body, n);
    exchange();
    if (response[8] != rc) {
        puts("Unexpected Create result: class / instance / expected / actual:");
        number(cls); number(inst); number(rc); number(response[8]);
    }
    CHECK(response[8] == rc);
    CHECK(accepted.kind == (rc == OMCI_RC_OK ? OMCI_ACCEPT_CONFIG : OMCI_ACCEPT_NONE));
}
static void create(u16 cls, u16 inst, const u8 *body, unsigned n)
{
    create_result(cls, inst, body, n, OMCI_RC_OK);
}
static void set(u16 cls, u16 inst, u16 mask, const u8 *body, unsigned n, u8 rc)
{
    CHECK(n <= 30);
    message(OMCI_MT_SET, cls, inst); omci_put_be16(request + 8, mask);
    if (n) memcpy(request + 10, body, n);
    exchange();
    if (response[8] != rc) {
        puts("Unexpected Set result: class / instance / mask / expected / actual:");
        number(cls); number(inst); number(mask); number(rc); number(response[8]);
    }
    CHECK(response[8] == rc);
    CHECK(accepted.kind == (rc == OMCI_RC_OK ? OMCI_ACCEPT_CONFIG : OMCI_ACCEPT_NONE));
}
static void get(u16 cls, u16 inst, u16 mask)
{
    message(OMCI_MT_GET, cls, inst); omci_put_be16(request + 8, mask);
    exchange(); CHECK(response[8] == OMCI_RC_OK && be16(response + 9) == mask);
}
static void del(u16 cls, u16 inst)
{
    message(OMCI_MT_DELETE, cls, inst); exchange(); CHECK(response[8] == OMCI_RC_OK);
}

static void identity_on_wire(void)
{
    static const u8 serial[8] = {'T', 'E', 'S', 'T', 1, 0x23, 0x45, 0x67};
    const u16 identity_mask = OMCI_ATTR_BIT(1) | OMCI_ATTR_BIT(2);

    reset();
    omci_onu_set_sn(&onu, serial);
    CHECK(omci_id_set_str(&onu.id, OMCI_ID_VENDOR, "TEST"));
    CHECK(omci_id_set_str(&onu.id, OMCI_ID_HW_VERSION, "LabRev1"));
    CHECK(omci_id_set_str(&onu.id, OMCI_ID_SW_VERSION0, "LabImage0"));
    CHECK(omci_id_set_str(&onu.id, OMCI_ID_SW_VERSION1, "LabImage1"));
    get(256, 0, identity_mask);
    CHECK(!memcmp(response + 11, "TESTLabRev1\0\0\0\0\0\0\0", 18));
    get(256, 0, OMCI_ATTR_BIT(3));
    CHECK(!memcmp(response + 11, serial, sizeof(serial)));
    get(OMCI_ME_SW_IMAGE, 0, OMCI_ATTR_BIT(1));
    CHECK(!memcmp(response + 11, "LabImage0\0\0\0\0\0", 14));
    get(OMCI_ME_SW_IMAGE, 1, OMCI_ATTR_BIT(1));
    CHECK(!memcmp(response + 11, "LabImage1\0\0\0\0\0", 14));
}

static void fake_ok_compatibility(void)
{
    const u8 serial[8] = {'T', 'E', 'S', 'T', 1, 0x23, 0x45, 0x67};
    u8 mds;

    reset();
    mds = onu.mds;
    message(OMCI_MT_SET, OMCI_ME_ONU_DATA, 1);
    exchange();
    CHECK(response[8] == OMCI_RC_UNKNOWN_INST && accepted.kind == OMCI_ACCEPT_NONE);
    CHECK(!onu.id.fake_ok && !onu.fake_ok_replies);
    CHECK(!omci_id_set_str(&onu.id, OMCI_ID_FAKE_OK, "2"));
    CHECK(omci_id_set_str(&onu.id, OMCI_ID_FAKE_OK, "1\n"));
    message(OMCI_MT_SET, OMCI_ME_ONU_DATA, 1);
    exchange();
    CHECK(response[8] == OMCI_RC_OK && accepted.kind == OMCI_ACCEPT_NONE);
    CHECK(onu.fake_ok_replies == 1 && onu.mds == mds && !onu.provisioned);
    exchange();
    CHECK(response[8] == OMCI_RC_OK && accepted.kind == OMCI_ACCEPT_NONE);
    CHECK(onu.fake_ok_replies == 1 && onu.dup_replay == 1);

    message(OMCI_MT_DELETE, OMCI_ME_EXT_VLAN, 1);
    request[2] &= ~0x40;
    omci_finalize(request);
    CHECK(omci_onu_input_ex(&onu, request, OMCI_LEN, response, &accepted) == 0);
    CHECK(accepted.kind == OMCI_ACCEPT_NONE && onu.fake_ok_replies == 1);

    message(OMCI_MT_GET, OMCI_ME_ONU_DATA, 1);
    omci_finalize(request);
    request[OMCI_LEN - 1] ^= 1;
    CHECK(omci_onu_input_ex(&onu, request, OMCI_LEN, response, &accepted) == 0);
    CHECK(onu.rx_bad_mic == 1 && onu.fake_ok_replies == 1);
    exchange();
    CHECK(response[8] == OMCI_RC_OK && !be16(response + 9));
    CHECK(onu.fake_ok_replies == 2);

    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
    exchange();
    CHECK(be16(response + 8) == onu.nrows && onu.fake_ok_replies == 2);
    message(OMCI_MT_CREATE, OMCI_ME_EXT_VLAN, 1);
    request[8] = 0xff;
    exchange();
    CHECK(response[8] == OMCI_RC_OK && accepted.kind == OMCI_ACCEPT_NONE);
    CHECK(!be16(response + 9) && !omci_inst_exists(&onu, OMCI_ME_EXT_VLAN, 1));
    CHECK(onu.fake_ok_replies == 3 && onu.mds == mds && !onu.provisioned);

    omci_onu_reinit(&onu, serial, 0);
    CHECK(onu.id.fake_ok == 1 && onu.fake_ok_replies == 0);
    CHECK(omci_id_set_str(&onu.id, OMCI_ID_FAKE_OK, "0"));
    message(OMCI_MT_SET, OMCI_ME_ONU_DATA, 1);
    exchange();
    CHECK(response[8] == OMCI_RC_UNKNOWN_INST && !onu.fake_ok_replies);
}

static void local_mib_edits(void)
{
    static union {
        struct gpon_mib_profile profile;
        u8 storage[sizeof(struct gpon_mib_profile) + 81];
    } local;
    struct gpon_mib_profile *profile = &local.profile;
    const u16 version = OMCI_ATTR_BIT(1), committed = OMCI_ATTR_BIT(2);
    const u16 present_cls = 4048, present_inst = 1;
    const u8 capped[20] = {0, 0, 0, 1, 0, 3, 0x0d, 0x40};
    struct omci_service_route route = {.gem_port = 500, .ctp_inst = 4};
    struct omci_vlan_service service;
    struct gpon_mib_query query = {.class_id = present_cls, .instance = present_inst,
                                   .attribute = 4, .offset = 29};
    unsigned row, count, replaced = 0, custom = 0;
    u8 ctp[15] = {};
    u16 mds;

    reset();
    onu.mds_adapt = false;
    create(OMCI_ME_GEM_TRAFFIC_DESC, 5, capped, sizeof(capped));
    ctp[8] = 5;
    CHECK(omci_store_put(&onu, OMCI_ME_GEM_CTP, 4, ctp, sizeof(ctp)));
    mds = onu.mds;
    omci_service_resource(&onu, &route, &service);
    CHECK(service.td_us_set && service.td_us.pir == 200000);
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
    exchange();
    count = be16(response + 8);

    memset(&local, 0, sizeof(local));
    profile->version = GPON_MIB_ABI_VERSION;
    profile->count = 7;
    profile->data_size = 81;
    profile->rules[0] = (struct gpon_mib_rule){
        .class_id = 7, .attribute = 1, .action = GPON_MIB_VALUE, .length = 14,
    };
    profile->rules[1] = (struct gpon_mib_rule){
        .class_id = 7, .attribute = 2, .action = GPON_MIB_HIDE,
    };
    profile->rules[2] = (struct gpon_mib_rule){
        .class_id = 7, .instance = 1, .action = GPON_MIB_HIDE,
    };
    profile->rules[3] = (struct gpon_mib_rule){
        .class_id = OMCI_ME_GEM_TRAFFIC_DESC, .instance = 5, .attribute = 2,
        .action = GPON_MIB_VALUE, .offset = 14, .length = 4,
    };
    profile->rules[4] = (struct gpon_mib_rule){
        .class_id = present_cls, .instance = present_inst, .action = GPON_MIB_PRESENT,
    };
    profile->rules[5] = (struct gpon_mib_rule){
        .class_id = present_cls, .instance = present_inst, .attribute = 1,
        .action = GPON_MIB_VALUE, .offset = 18, .length = 2,
    };
    profile->rules[6] = (struct gpon_mib_rule){
        .class_id = present_cls, .instance = present_inst, .attribute = 4,
        .action = GPON_MIB_TABLE, .offset = 20, .length = 61,
    };
    memcpy(profile->data, "LabImage123456", 14);
    profile->data[18] = 0xab;
    profile->data[19] = 0xcd;
    for (row = 0; row < 61; row++)
        profile->data[20 + row] = row;
    CHECK(omci_mib_profile_valid(profile, sizeof(*profile) + 81));
    CHECK(!omci_mib_profile_valid(profile, sizeof(*profile) + 80));
    profile->rules[0].length = 13;
    CHECK(!omci_mib_profile_valid(profile, sizeof(*profile) + 81));
    profile->rules[0].length = 14;
    profile->rules[6].attribute = 1;
    CHECK(!omci_mib_profile_valid(profile, sizeof(*profile) + 81));
    profile->rules[6].attribute = 4;
    onu.mib_profile = profile;

    message(OMCI_MT_GET, 7, 0);
    omci_put_be16(request + 8, version | committed | OMCI_ATTR_BIT(3));
    exchange();
    CHECK(response[8] == OMCI_RC_ATTR_FAILED);
    CHECK(be16(response + 9) == (version | OMCI_ATTR_BIT(3)));
    CHECK(be16(response + 36) == committed);
    CHECK(!memcmp(response + 11, profile->data, 14));

    message(OMCI_MT_GET, 7, 1);
    omci_put_be16(request + 8, version);
    exchange();
    CHECK(response[8] == OMCI_RC_UNKNOWN_INST);
    get(present_cls, present_inst, OMCI_ATTR_BIT(1) | OMCI_ATTR_BIT(4));
    CHECK(be16(response + 11) == 0xabcd && be16(response + 15) == 61);
    message(OMCI_MT_GET_NEXT, present_cls, present_inst);
    omci_put_be16(request + 8, OMCI_ATTR_BIT(4));
    omci_put_be16(request + 10, 2);
    exchange();
    CHECK(response[8] == OMCI_RC_OK && be16(response + 9) == OMCI_ATTR_BIT(4));
    CHECK(response[11] == 58 && response[13] == 60 && response[14] == 0);
    omci_mib_query(&onu, &query);
    CHECK(query.result == OMCI_RC_OK && query.source == GPON_MIB_OVERRIDE);
    CHECK(query.table && query.length == 61 && query.value[0] == 29 && query.value[31] == 60);

    get(OMCI_ME_GEM_TRAFFIC_DESC, 5, OMCI_ATTR_BIT(2));
    CHECK(!memcmp(response + 11, "\0\0\0\0", 4));
    omci_service_resource(&onu, &route, &service);
    CHECK(service.td_us_set && !service.td_us.pir && service.td_us.cir == 1);
    CHECK(onu.mds == mds && !memcmp(omci_store_find(&onu, 280, 5)->body, capped, 20));

    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
    exchange();
    CHECK(be16(response + 8) == count + 2);
    /* Let the writer reuse the previous profile immediately. */
    u8 previous_version[14];
    memcpy(previous_version, profile->data, sizeof(previous_version));
    onu.mib_profile = NULL;
    memset(profile->data, 0xa5, sizeof(previous_version));
    for (row = 0; row < count + 2; row++) {
        message(OMCI_MT_MIB_UPLOAD_NX, OMCI_ME_ONU_DATA, 0);
        omci_put_be16(request + 8, row);
        exchange();
        CHECK(!(be16(response + 8) == 7 && be16(response + 10) == 1));
        if (be16(response + 8) == present_cls) {
            CHECK(be16(response + 10) == present_inst && be16(response + 12) == OMCI_ATTR_BIT(1));
            CHECK(be16(response + 14) == 0xabcd);
            custom++;
        }
        if (be16(response + 8) == 7 && (be16(response + 12) & version)) {
            CHECK(be16(response + 12) == version);
            CHECK(!memcmp(response + 14, previous_version, sizeof(previous_version)));
            replaced++;
        }
    }
    CHECK(custom == 1 && replaced == 1);
    memcpy(profile->data, previous_version, sizeof(previous_version));
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
    exchange();
    CHECK(be16(response + 8) == count);
    onu.mib_profile = profile;
    profile->rules[3].attribute = 0;
    profile->rules[3].action = GPON_MIB_HIDE;
    profile->rules[3].length = 0;
    omci_service_resource(&onu, &route, &service);
    CHECK(!service.td_us_set);
    onu.mib_profile = NULL;
    omci_service_resource(&onu, &route, &service);
    CHECK(service.td_us_set && service.td_us.pir == 200000);
    onu.mib_profile = profile;
    message(OMCI_MT_MIB_RESET, OMCI_ME_ONU_DATA, 0);
    exchange();
    CHECK(onu.mib_profile == profile && !onu.store_n);
    omci_onu_reinit(&onu, (const u8 *)"TEST0000", 0);
    CHECK(onu.mib_profile == profile);
    get(present_cls, present_inst, OMCI_ATTR_BIT(1));
}

static void mapper(u16 inst, u16 root, u8 type, const u16 branches[8])
{
    u8 b[21] = {0};
    omci_put_be16(b, root);
    for (unsigned i=0;i<8;i++) omci_put_be16(b + 2 + 2*i, branches[i]);
    b[18] = 1; b[19] = 0; b[20] = type;
    create(OMCI_ME_PBIT_MAPPER, inst, b, sizeof(b));
}

static void mapper_protocol(void)
{
    const u16 branches[8] = {0, 0xffff, 1, 2, 3, 4, 5, 6};
    u8 map[24], bytes[27], old_body[OMCI_STORE_BODY], mds;
    unsigned i, n, rows;
    reset(); mapper(1, 0xffff, 0, branches); mapper(2, 0x101, 1, branches);
    for (i=0;i<24;i++) map[i] = i * 37 + 19;
    set(130, 1, OMCI_ATTR_BIT(11), map, 24, OMCI_RC_OK);
    get(130, 1, OMCI_ATTR_BIT(11)); CHECK(!memcmp(response + 11, map, 24));
    get(130, 2, OMCI_ATTR_BIT(11)); for (i=0;i<24;i++) CHECK(!response[11+i]);
    CHECK(onu.vlan.attr_owed == 0);
    message(OMCI_MT_GET_NEXT, 130, 1); omci_put_be16(request + 8, OMCI_ATTR_BIT(11));
    exchange(); CHECK(response[8] == OMCI_RC_PARAM_ERROR);
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0); exchange();
    rows = be16(response + 8); CHECK(rows == onu.nrows + 4);
    for (n=0,i=onu.nrows;i<rows;i++,n++) {
        message(OMCI_MT_MIB_UPLOAD_NX, OMCI_ME_ONU_DATA, 0);
        omci_put_be16(request + 8, i); exchange();
        CHECK(be16(response + 8) == 130 && be16(response + 10) == 1 + n/2);
        CHECK(be16(response + 12) == (n%2 ? 0x0020 : 0xffd8));
        if (n==1) CHECK(!memcmp(response + 14, map, 24));
        if (n==3) for (unsigned j=0;j<24;j++) CHECK(!response[14+j]);
    }
    memcpy(pool_before, onu.pool, sizeof(pool_before));
    memcpy(old_body, omci_store_find(&onu, 130, 2)->body, sizeof(old_body));
    mds = onu.mds;
    /* A new pool mapping followed by an invalid scalar must allocate nothing. */
    memcpy(bytes, map, 24); bytes[24] = 8;
    set(130, 2, OMCI_ATTR_BIT(11) | OMCI_ATTR_BIT(12), bytes, 25, OMCI_RC_ATTR_FAILED);
    CHECK(!memcmp(pool_before, onu.pool, sizeof(pool_before)) && onu.mds == mds);
    CHECK(!memcmp(old_body, omci_store_find(&onu, 130, 2)->body, sizeof(old_body)));
    bytes[24] = 7;
    set(130, 2, OMCI_ATTR_BIT(11) | OMCI_ATTR_BIT(12), bytes, 25, OMCI_RC_OK);
    get(130, 2, OMCI_ATTR_BIT(11) | OMCI_ATTR_BIT(12));
    CHECK(!memcmp(response + 11, bytes, 25));
    for (i=0;i<256;i++) {
        u8 b = i;
        set(130, 2, OMCI_ATTR_BIT(10), &b, 1, i<=1 ? OMCI_RC_OK : OMCI_RC_ATTR_FAILED);
        set(130, 2, OMCI_ATTR_BIT(12), &b, 1, i<=7 ? OMCI_RC_OK : OMCI_RC_ATTR_FAILED);
        set(130, 2, OMCI_ATTR_BIT(13), &b, 1, i<=9 && i!=5 ? OMCI_RC_OK : OMCI_RC_ATTR_FAILED);
    }
    del(130, 1); mapper(1, 0xffff, 0, branches);
    get(130, 1, OMCI_ATTR_BIT(11)); for (i=0;i<24;i++) CHECK(!response[11+i]);
    /* Create uses parameter error plus the exact execution mask. */
    for (i=0;i<3;i++) {
        u8 b[21] = {0}; unsigned off = 18 + i;
        b[0]=b[1]=0xff; b[off] = i==0 ? 2 : i==1 ? 8 : 5;
        create_result(130, 77, b, 21, OMCI_RC_PARAM_ERROR);
        CHECK(be16(response + 9) == (i==0 ? 0x0040 : i==1 ? 0x0010 : 0x0008));
        CHECK(!omci_store_find(&onu, 130, 77));
    }
    /* Explicit null branch discards; IW instance zero is still a reference. */
    struct gpon_pbit_map m = {0}; u16 iw = 0x1234;
    m.iw_tp[1]=0xffff;
    CHECK(gpon_pbit_map_lookup(&m,0,&iw) && iw==0);
    CHECK(!gpon_pbit_map_lookup(&m,1,&iw));
    CHECK(!gpon_pbit_map_lookup(&m,8,&iw));
    message(OMCI_MT_MIB_RESET, OMCI_ME_ONU_DATA, 0); exchange();
    CHECK(!onu.store_n);
    for (i=0;i<OMCI_POOL_MAX;i++) CHECK(!onu.pool[i].used);
}

static void pool_and_veip(void)
{
    u8 b[28] = {0}, before_body[OMCI_STORE_BODY];
    const u16 branches[8] = {1,1,1,1,1,1,1,1};
    unsigned i;
    reset(); mapper(1,0xffff,0,branches);
    /* Two new VEIP scalar slots with only one free must not reserve the first. */
    for (i=0;i<OMCI_POOL_MAX-1;i++) {
        onu.pool[i].used=true; onu.pool[i].class_id=0xffee; onu.pool[i].inst=i;
    }
    memcpy(pool_before, onu.pool, sizeof(pool_before));
    set(OMCI_ME_VEIP,OMCI_VEIP_INST,OMCI_ATTR_BIT(1)|OMCI_ATTR_BIT(4),b,3,OMCI_RC_ATTR_FAILED);
    CHECK(!memcmp(pool_before, onu.pool, sizeof(pool_before)));
    onu.pool[OMCI_POOL_MAX-1].used=true;
    onu.pool[OMCI_POOL_MAX-1].class_id=0xffee;
    memcpy(pool_before, onu.pool, sizeof(pool_before));
    memcpy(before_body,omci_store_find(&onu,130,1)->body,sizeof(before_body));
    set(130,1,OMCI_ATTR_BIT(10)|OMCI_ATTR_BIT(11),b,25,OMCI_RC_ATTR_FAILED);
    CHECK(!memcmp(before_body,omci_store_find(&onu,130,1)->body,sizeof(before_body)));
    CHECK(!memcmp(pool_before,onu.pool,sizeof(pool_before)));
    reset();
    for (i=0;i<256;i++) {
        u8 state=i;
        set(OMCI_ME_VEIP,OMCI_VEIP_INST,OMCI_ATTR_BIT(1),&state,1,i<=1?OMCI_RC_OK:OMCI_RC_ATTR_FAILED);
    }
    b[0]=0; memset(b+1,'T',25); b[26]=0x12; b[27]=0x34;
    set(329,OMCI_VEIP_INST,OMCI_ATTR_BIT(1)|OMCI_ATTR_BIT(3)|OMCI_ATTR_BIT(4),b,28,OMCI_RC_OK);
    /* Baseline Get has 25 value octets, unlike Set's 30. */
    get(329,OMCI_VEIP_INST,OMCI_ATTR_BIT(3));
    CHECK(!memcmp(response+11,b+1,25));
    get(329,OMCI_VEIP_INST,OMCI_ATTR_BIT(1)|OMCI_ATTR_BIT(4));
    CHECK(response[11]==b[0] && !memcmp(response+12,b+26,2));
    get(329,OMCI_VEIP_INST,OMCI_ATTR_BIT(5)); CHECK(be16(response+11)==0xffff);
    create_result(329,0x1234,b,1,OMCI_RC_NOT_SUPPORTED);
    message(OMCI_MT_DELETE,329,OMCI_VEIP_INST);exchange();CHECK(response[8]==OMCI_RC_NOT_SUPPORTED);
}

#ifndef HG1_SERVICE_MODELS_ONLY
static struct omci_service_route routes[64];
static struct omci_service_graph_stats stats;
static struct omci_service_policy policy, policy_before;
#if !defined(__mips__) && !defined(HG1_PACKET_ADAPTER_TEST)
#include <stdarg.h>
#include <stdlib.h>
struct seq_file { char data[65536]; unsigned count; };
static struct { struct omci_onu *onu; } luna_omci;
static unsigned int snapshot_locks;
static u8 diagnostic_live_mask;
#define GFP_KERNEL 0
#define spin_lock_irqsave(lock, flags) do { (void)(lock); (flags)=0; CHECK(!snapshot_locks++); } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(lock); (void)(flags); CHECK(snapshot_locks--==1); } while (0)
static int luna_omci_lock;
static void *kzalloc(size_t size,int flags) { (void)flags;CHECK(size<=16384);return calloc(1,size); }
#define kfree free
static void seq_printf(struct seq_file *s,const char *format,...)
{
    /* A withdrawal races the first output operation after sampling. */
    diagnostic_live_mask = 0;
    va_list ap;CHECK(!snapshot_locks);va_start(ap,format);
    int n=vsnprintf(s->data+s->count,sizeof(s->data)-s->count,format,ap);va_end(ap);
    CHECK(n>=0 && (unsigned)n<sizeof(s->data)-s->count);s->count+=n;
}
static void seq_puts(struct seq_file *s,const char *text) {seq_printf(s,"%s",text);}
static void seq_putc(struct seq_file *s,int ch) {seq_printf(s,"%c",ch);}
static u64 luna_packet_route_snapshot(const struct omci_service_policy *p, u8 *installed, u8 *flow, u64 *instance)
{
    memset(installed, diagnostic_live_mask, OMCI_POLICY_ROUTES);
    memset(flow, 5, OMCI_POLICY_ROUTES);
    *instance = 0x11223344;
    return 11;
}
/* Exercise the real publisher and formatter under the test lock above. */
#define DEFINE_SPINLOCK(name) int name
#define EXPORT_SYMBOL(name)
static bool diagnostic_receive_ready;
static bool luna_gpon_receive_ready(void) { return diagnostic_receive_ready; }
#include "luna_rx_binding.h"
#include "luna_rx_binding.inc"
#include "luna_service_policy.inc"
static const char *render_diagnostic(void)
{
    static struct seq_file output;
    memset(&output,0,sizeof(output));
    CHECK(!luna_service_policy_show(&output,NULL));CHECK(!snapshot_locks);
    return output.data;
}
static void diagnostic(void)
{
    fputs(render_diagnostic(),stdout);
}
#endif
static unsigned route_count, route_limit;
static int collect(void *ctx, const struct omci_service_route *r)
{
    (void)ctx;
    if (route_count >= route_limit) return -ENOSPC;
    CHECK(route_count < 64); routes[route_count++] = *r;
    return 0;
}
static int walk(unsigned limit)
{
    route_count=0; route_limit=limit; memset(routes,0xa5,sizeof(routes));
    return omci_service_graph_walk(&onu,collect,NULL,&stats);
}
static void bridge(u16 inst) { u8 b[17]={0};create(45,inst,b,sizeof(b)); }
static void port(u16 inst,u16 br,u8 type,u16 tp)
{
    u8 b[14]={0};omci_put_be16(b,br);b[2]=inst;b[3]=type;omci_put_be16(b+4,tp);
    create(47,inst,b,sizeof(b));
}
static void ctp(u16 inst,u16 gem,u16 tc,u8 dir)
{
    u8 b[14]={0};omci_put_be16(b,gem);omci_put_be16(b+2,tc);b[4]=dir;
    create(268,inst,b,sizeof(b));
}
static void iw(u16 cls,u16 inst,u16 ct,u8 option,u16 profile)
{
    u8 b[10]={0};omci_put_be16(b,ct);b[2]=option;omci_put_be16(b+3,profile);
    omci_put_be16(b+7,9);create(cls,inst,b,sizeof(b));
}
static void evto(u16 inst,u8 type,u16 ptr)
{
    u8 b[3]={type,ptr>>8,ptr};create(171,inst,b,3);
}
static void legacy_vlan_create(u16 inst,u8 association,u16 target,u8 up,u16 tci,u8 ds)
{
    u8 b[7]={up,tci>>8,tci,ds,association,target>>8,target};create(78,inst,b,7);
}
static void simple(bool veip)
{
    reset();bridge(1);ctp(1,500,0x8001,3);iw(266,1,1,1,1);
    port(1,1,5,1);port(2,1,veip?11:1,veip?OMCI_VEIP_INST:0x101);
}

static void typed_bridges(void)
{
    struct omci_service_path legacy;
    for (unsigned veip=0;veip<2;veip++) {
        simple(veip);
        CHECK(walk(64)==0 && route_count==1 && stats.routes==1 && !stats.unresolved);
        CHECK(routes[0].uni_class==(veip?329:11));
        CHECK(routes[0].uni_inst==(veip?OMCI_VEIP_INST:0x101));
        CHECK(routes[0].gem_port==500 && routes[0].bridge==1 && routes[0].direction==3);
        CHECK(!(routes[0].flags & OMCI_SERVICE_ALLOC_KNOWN));
        CHECK(omci_service_resolve(&onu,500,&legacy)&OMCI_SVC_BRIDGE);
        CHECK(legacy.tp_type==5 && omci_service_bridge_of_gem(&onu,500)==1);
        for (unsigned t=0;t<16;t++) {
            u8 type=t;set(47,1,OMCI_ATTR_BIT(3),&type,1,OMCI_RC_OK);
            CHECK(!walk(64) && route_count==(t==5));
            CHECK(!!(omci_service_resolve(&onu,500,&legacy)&OMCI_SVC_BRIDGE)==(t==5));
        }
    }
    simple(false);
    /* A real IW in another bridge cannot borrow this bridge's UNI. */
    bridge(2);u8 b[2]={0,2};set(47,1,OMCI_ATTR_BIT(1),b,2,OMCI_RC_OK);
    CHECK(!walk(64) && !route_count && stats.unresolved);
    simple(false);port(3,1,1,0x102);
    CHECK(!walk(64) && route_count==2);
    CHECK(omci_service_resolve(&onu,500,&legacy)&OMCI_SVC_AMBIGUOUS);
    CHECK(!omci_service_bridge_of_gem(&onu,500));
    CHECK(walk(1)==-ENOSPC && route_count==1);
    CHECK(walk(0)==-ENOSPC && !route_count);
    CHECK(omci_service_graph_walk(NULL,collect,NULL,&stats)==-EINVAL);
}

static void mapper_routes_and_stages(void)
{
    const u16 branches[8]={1,2,1,2,0xffff,0xffff,1,2};
    u8 b[24];u16 read_iw[8];u8 mode,def,map[24];
    reset();bridge(1);mapper(1,0xffff,0,branches);
    ctp(1,500,0x8001,3);ctp(2,400,0x8001,3);
    iw(266,1,1,5,1);iw(266,2,2,5,1);
    port(1,1,3,1);port(OMCI_VEIP_INST,1,11,OMCI_VEIP_INST);
    b[0]=0;b[1]=0;set(262,0x8001,OMCI_ATTR_BIT(1),b,2,OMCI_RC_OK);
    CHECK(!walk(64) && route_count==2 && !stats.unresolved);
    CHECK(routes[0].pbit_mask==0x45 && routes[1].pbit_mask==0x8a);
    CHECK(routes[0].alloc_id==0 && (routes[0].flags&OMCI_SERVICE_ALLOC_KNOWN));
    CHECK(routes[1].alloc_id==0 && routes[1].tcont_inst==routes[0].tcont_inst);
    b[0]=b[1]=0xff;set(262,0x8001,OMCI_ATTR_BIT(1),b,2,OMCI_RC_OK);
    CHECK(!walk(64) && route_count==2 && !(routes[0].flags&OMCI_SERVICE_ALLOC_KNOWN));
    b[0]=b[1]=0;set(262,0x8001,OMCI_ATTR_BIT(1),b,2,OMCI_RC_OK);
    for (unsigned i=0;i<24;i++) b[i]=0x81+i;
    set(130,1,OMCI_ATTR_BIT(11),b,24,OMCI_RC_OK);
    CHECK(omci_service_mapper(&onu,1,read_iw,map,&mode,&def));
    CHECK(!memcmp(map,b,24) && !memcmp(read_iw,branches,sizeof(branches)) && mode==1 && def==0);
    evto(0,10,OMCI_VEIP_INST);evto(1,0,OMCI_VEIP_INST);evto(2,0,1);evto(3,1,1);
    CHECK(!walk(64) && route_count==2 && routes[0].evto_mask==0x0f);
    for(unsigned i=0;i<4;i++) CHECK(routes[0].evto[i]==i && routes[1].evto[i]==i);
    del(171,1);evto(4,5,1);
    CHECK(!walk(64) && route_count==2 && routes[0].evto_mask==0x1d && routes[1].evto_mask==0x0d);
    CHECK(routes[0].evto[OMCI_SERVICE_IW]==4);
    del(171,3);evto(5,10,OMCI_VEIP_INST);
    CHECK(!walk(64) && !route_count && stats.conflicts==2);
    del(171,5);
    b[0]=1;set(329,OMCI_VEIP_INST,OMCI_ATTR_BIT(1),b,1,OMCI_RC_OK);
    CHECK(!walk(64) && route_count==2 && stats.locked==2);
    b[0]=0;set(329,OMCI_VEIP_INST,OMCI_ATTR_BIT(1),b,1,OMCI_RC_OK);
    CHECK(!walk(64) && route_count==2 && !stats.locked);
    /* Root types are not bridge-port TP types. Direct VEIP uses mapper 7. */
    b[0]=OMCI_VEIP_INST>>8;b[1]=(u8)OMCI_VEIP_INST;
    set(130,1,OMCI_ATTR_BIT(1),b,2,OMCI_RC_OK);b[0]=7;
    set(130,1,OMCI_ATTR_BIT(13),b,1,OMCI_RC_OK);
    CHECK(!walk(64) && route_count==2 && !(routes[0].flags&OMCI_SERVICE_BRIDGED));
    b[0]=1;b[1]=1;set(130,1,OMCI_ATTR_BIT(1),b,2,OMCI_RC_OK);b[0]=1;
    set(130,1,OMCI_ATTR_BIT(13),b,1,OMCI_RC_OK);
    CHECK(!walk(64) && route_count==2 && routes[0].uni_class==11);
    set(11,0x101,OMCI_ATTR_BIT(5),b,1,OMCI_RC_OK);
    CHECK(!walk(64) && stats.locked==2);
    b[0]=0;set(11,0x101,OMCI_ATTR_BIT(5),b,1,OMCI_RC_OK);
    b[0]=1;set(264,0x101,OMCI_ATTR_BIT(2),b,1,OMCI_RC_OK);
    CHECK(!walk(64) && stats.locked==2);
}

static void directions_and_multicast(void)
{
    u8 b[2];
    simple(false);
    for (unsigned dir=0;dir<5;dir++) {
        b[0]=dir;set(268,1,OMCI_ATTR_BIT(3),b,1,OMCI_RC_OK);
        CHECK(!walk(64) && route_count==(dir>=1 && dir<=3));
        if(route_count) CHECK(routes[0].direction==dir);
    }
    b[0]=3;set(268,1,OMCI_ATTR_BIT(3),b,1,OMCI_RC_OK);
    for (unsigned gem=0;gem<=4096;gem++) {
        b[0]=gem>>8;b[1]=gem;set(268,1,OMCI_ATTR_BIT(1),b,2,OMCI_RC_OK);
        CHECK(!walk(64) && route_count==(gem<4096));
        if(route_count) CHECK(routes[0].gem_port==gem);
    }
    simple(false);ctp(2,500,0x8001,3);iw(266,2,2,1,1);port(3,1,5,2);
    CHECK(!walk(64) && route_count==2 && routes[0].ctp_inst!=routes[1].ctp_inst);
    /* An explicit multicast CTP, not a fixed assumed GEM 4095. */
    reset();bridge(0);ctp(0,3000,0,2);iw(281,0,0,0,0);
    port(0,0,6,0);port(1,0,11,OMCI_VEIP_INST);evto(0,6,0);
    CHECK(!walk(64) && route_count==1 && routes[0].gem_port==3000);
    CHECK(routes[0].direction==2 && (routes[0].flags&OMCI_SERVICE_MULTICAST));
    CHECK(routes[0].evto_mask==(1u<<OMCI_SERVICE_IW) && routes[0].evto[OMCI_SERVICE_IW]==0);
    const u16 branches[8]={0,0,0,0,0,0,0,0};mapper(0,0x101,1,branches);
    CHECK(!walk(64) && route_count==2 && routes[1].uni_class==11 && routes[1].pbit_mask==0xff);
    ctp(1,2000,0x8001,3);iw(266,0,1,5,0);
    CHECK(!walk(64) && route_count==1 && stats.conflicts==2);
    /* Removing either typed object cannot leave a stale route. */
    del(266,0);del(268,0);CHECK(!walk(64) && !route_count);
    simple(false);struct omci_me_inst *e=omci_store_find(&onu,266,1);
    for(unsigned n=0;n<12;n++) {e->blen=n;CHECK(!walk(64) && !route_count);}
    e->blen=12;CHECK(!walk(64) && route_count==1);
    message(OMCI_MT_MIB_RESET,OMCI_ME_ONU_DATA,0);exchange();
    CHECK(!walk(64) && !route_count && !stats.interworking_points);
}

static void policy_build(void)
{
    CHECK(!omci_service_policy_build(&onu,&policy));CHECK(policy.ready);
    CHECK(policy.routes==policy.graph.routes);
}
static void evto_rule(u16 inst,struct gpon_ext_vlan_row *r)
{
    u8 row[16];gpon_ext_vlan_row_encode(r,row);
    set(171,inst,OMCI_ATTR_BIT(6),row,16,OMCI_RC_OK);
}
static void filter(u16 port,u16 tci,u8 mode)
{
    u8 b[26]={0};omci_put_be16(b,tci);b[24]=mode;b[25]=1;create(84,port,b,26);
}
static struct gpon_vlan_packet ethernet(u16 tci)
{
    struct gpon_vlan_packet p={.ethertype=0x8863,.ether_offset=16,.tags=1};
    p.tag[0].tpid=0x8100;p.tag[0].tci=tci;return p;
}
static void policy_packets(void)
{
    struct omci_policy_choice choice, before;
    struct omci_policy_query q={.endpoints={.veip=OMCI_VEIP_INST,.veip_present=true}};
    struct gpon_ext_vlan_row r={.f_out_pri=15,.f_in_pri=8,.f_out_vid=4096,.f_in_vid=100,
        .t_remove=1,.t_out_pri=15,.t_in_pri=8,.t_in_vid=500,.t_in_tpid=4};
    u8 b[24]={0,2};
    simple(true);evto(1,10,OMCI_VEIP_INST);evto_rule(1,&r);
    set(171,1,OMCI_ATTR_BIT(5),b+1,1,OMCI_RC_OK);filter(1,500,0x10);
    policy_build();CHECK(policy.routes==1 && policy.programs==1 && policy.filters==1 && !policy.mappers);
    CHECK(!policy.route[0].blocked);
#if !defined(__mips__) && !defined(HG1_PACKET_ADAPTER_TEST)
    diagnostic_receive_ready = true;
    luna_rx_binding_set(77, 261, true);
    luna_rx_binding_set(5, 389, true);
    luna_omci.onu=&onu;diagnostic();
    diagnostic_live_mask = 3;
    const char *snapshot = render_diagnostic();
    CHECK(strstr(snapshot, "\"packet_engine_active\":true"));
    CHECK(strstr(snapshot, "\"installed\":3"));
    CHECK(strstr(snapshot, "\"policy_generation\":\"000000000000000b\""));
    CHECK(strstr(snapshot, "\"installed_flow\":5"));
    luna_rx_binding_set(5, 500, true);
    diagnostic_live_mask = 3;
    diagnostic();
    luna_rx_binding_set(5, 389, true);

#endif
    struct gpon_vlan_packet p=ethernet(3u<<13|100),input=p;
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    CHECK(choice.packet.tag[0].tci==(3u<<13|500));CHECK(!memcmp(&input,&p,sizeof(p)));
    /* The bridge filter sees the output of the UNI transform, not VID 100. */
    b[0]=0;b[1]=100;set(84,1,OMCI_ATTR_BIT(1),b,24,OMCI_RC_OK);
    policy_build();before=choice;
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_DISCARD);
    CHECK(!memcmp(&choice,&before,sizeof(choice)));
    /* A failed later stage must not leave the caller's packet translated. */
    CHECK(omci_policy_route_run(&policy,0,false,&p)==GPON_PACKET_DISCARD);
    CHECK(!memcmp(&input,&p,sizeof(p)));
    u8 values[24]={1,244};set(84,1,OMCI_ATTR_BIT(1),values,24,OMCI_RC_OK);policy_build();
    q.downstream=true;q.gem=500;p=ethernet(3u<<13|500);
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    CHECK(choice.packet.tag[0].tci==(3u<<13|100));
    q.gem=501;CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_DISCARD);
    q.gem=500;
    struct omci_policy_query other={.endpoints={.ethernet=OMCI_VEIP_INST,.ethernet_present=true},
                                   .gem=500,.downstream=true};
    CHECK(omci_policy_select(&policy,&other,&p,&choice)==OMCI_POLICY_DISCARD);
    policy_before=policy;
    del(171,1);CHECK(!memcmp(&policy,&policy_before,sizeof(policy)));
    policy_build();CHECK(!policy.programs);CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    CHECK(choice.packet.tag[0].tci==p.tag[0].tci);
    /* Two input paths to a single GEM with incompatible tag output are ambiguous. */
    ctp(2,500,0x8001,3);iw(266,2,2,1,1);port(3,1,5,2);evto(2,5,2);r.f_in_vid=500;r.t_in_vid=700;
    evto_rule(2,&r);set(171,2,OMCI_ATTR_BIT(5),values+2,1,OMCI_RC_OK); // mode zero
    q.downstream=false;p=ethernet(500);policy_build();before=choice;
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_AMBIGUOUS);
    CHECK(!memcmp(&choice,&before,sizeof(choice)));
    /* Learned-address-only forwarding is explicitly blocked without a GEM FDB. */
    b[0]=0x16;set(84,1,OMCI_ATTR_BIT(2),b,1,OMCI_RC_OK);policy_build();
    CHECK(policy.route[0].blocked&OMCI_POLICY_FDB_REQUIRED);
}
static void wire_policy(void)
{
    const struct omci_service_endpoints endpoints = {
        .ethernet = 0x101, .veip = OMCI_VEIP_INST,
        .ethernet_present = true, .veip_present = true
    };
    const u16 branches[8] = { 2, 2, 2, 2, 3, 3, 3, 3 };
    struct gpon_ext_vlan_row row = {
        .f_out_pri = 15, .f_out_vid = 4096, .f_in_pri = 8, .f_in_vid = 40,
        .t_remove = 1, .t_out_pri = 15, .t_in_pri = 8, .t_in_vid = 100, .t_in_tpid = 4
    };
    struct omci_policy_choice choice;
    struct gpon_vlan_packet packet;
    u8 mode;

    simple(true);
    bridge(2);
    mapper(2, 0xffff, 0, branches);
    ctp(2, 600, 0x8001, 3);
    ctp(3, 601, 0x8001, 3);
    iw(266, 2, 2, 5, 2);
    iw(266, 3, 3, 5, 2);
    port(3, 2, 3, 2);
    port(4, 2, 1, 0x101);
    filter(1, 100, 0x10);
    filter(3, 200, 0x10);
    evto(1, 10, OMCI_VEIP_INST);
    evto_rule(1, &row);
    mode = 1;
    set(171, 1, OMCI_ATTR_BIT(5), &mode, 1, OMCI_RC_OK);
    policy_build();
    CHECK(policy.routes == 3);

    /* The received service VLAN stays on the wire. Inversion is needed only
     * to check what the independent upstream EVTO and ANI rules would emit. */
    packet = ethernet(100 | 0xb000);
    CHECK(omci_policy_select_wire(&policy, &endpoints, false, 0, &packet, &choice) == OMCI_POLICY_FORWARD);
    CHECK(policy.route[choice.route].path.gem_port == 500);
    CHECK(!memcmp(&packet, &choice.packet, sizeof(packet)));
    for (unsigned int pri = 0; pri < 8; pri++) {
        packet = ethernet(200 | (pri << 13));
        CHECK(omci_policy_select_wire(&policy, &endpoints, false, 0, &packet, &choice) == OMCI_POLICY_FORWARD);
        CHECK(policy.route[choice.route].path.gem_port == (pri < 4 ? 600 : 601));
        CHECK(!memcmp(&packet, &choice.packet, sizeof(packet)));
    }
    packet = ethernet(40);
    CHECK(omci_policy_select_wire(&policy, &endpoints, false, 0, &packet, &choice) == OMCI_POLICY_DISCARD);
    CHECK(omci_policy_select_wire(&policy, &endpoints, true, 600, &packet, &choice) == OMCI_POLICY_FORWARD);
    CHECK(!memcmp(&packet, &choice.packet, sizeof(packet)));
    CHECK(omci_policy_select_wire(&policy, &endpoints, true, 500, NULL, &choice) == OMCI_POLICY_FORWARD);
    CHECK(omci_policy_select_wire(&policy, &endpoints, true, 7, NULL, &choice) == OMCI_POLICY_DISCARD);

    /* A collision stays ambiguous even though the first endpoint already
     * yielded a valid frame. A locked endpoint does not participate. */
    del(84, 3);
    filter(3, 100, 0x10);
    policy_build();
    packet = ethernet(100);
    CHECK(omci_policy_select_wire(&policy, &endpoints, false, 0, &packet, &choice) == OMCI_POLICY_AMBIGUOUS);
    mode = 1;
    set(11, 0x101, OMCI_ATTR_BIT(5), &mode, 1, OMCI_RC_OK);
    policy_build();
    CHECK(omci_policy_select_wire(&policy, &endpoints, false, 0, &packet, &choice) == OMCI_POLICY_FORWARD);
    CHECK(policy.route[choice.route].path.gem_port == 500);
    CHECK(omci_policy_select_wire(&policy, &endpoints, true, 600, NULL, &choice) == OMCI_POLICY_DISCARD);
}

static void policy_mapper_and_capacity(void)
{
    const u16 branches[8]={1,2,1,2,0xffff,0xffff,1,2};
    struct omci_policy_query q={.endpoints={.veip=OMCI_VEIP_INST,.veip_present=true}};
    struct omci_policy_choice choice;
    u8 b[24]={0};
    reset();mapper(1,OMCI_VEIP_INST,7,branches);ctp(1,500,0x8001,3);ctp(2,400,0x8001,3);
    iw(266,1,1,5,1);iw(266,2,2,5,1);policy_build();
    CHECK(policy.routes==2 && policy.mappers==1);
    for(unsigned pri=0;pri<8;pri++) {
        struct gpon_vlan_packet p=ethernet(pri<<13|200);
        enum omci_policy_result rc=omci_policy_select(&policy,&q,&p,&choice);
        CHECK(rc==(branches[pri]==0xffff?OMCI_POLICY_DISCARD:OMCI_POLICY_FORWARD));
        if(rc==OMCI_POLICY_FORWARD)CHECK(policy.route[choice.route].path.gem_port==(branches[pri]==1?500:400));
    }
    /* DSCP chooses the branch and does not insert a priority tag. */
    b[0]=0;set(130,1,OMCI_ATTR_BIT(10),b,1,OMCI_RC_OK);
    b[0]=0x20;set(130,1,OMCI_ATTR_BIT(11),b,24,OMCI_RC_OK);policy_build();
    struct gpon_vlan_packet p={.ethertype=0x0800,.protocols=GPON_PACKET_IP};
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD);
    CHECK(policy.route[choice.route].path.gem_port==400 && !choice.packet.tags);
    q.downstream=true;q.gem=500;p.tags=1;p.tag[0].tpid=0x8100;p.tag[0].tci=1u<<13;
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_FORWARD); // DS ignores US branch selection
    b[0]=1;set(329,OMCI_VEIP_INST,OMCI_ATTR_BIT(1),b,1,OMCI_RC_OK);policy_build();
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_DISCARD);
    /* 8 ANI ports x 9 UNI ports exceed 64 complete paths but fit 128 MEs. */
    reset();bridge(1);
    for(unsigned i=0;i<9;i++)port(100+i,1,11,OMCI_VEIP_INST);
    for(unsigned i=0;i<8;i++){ctp(i,500+i,0x8001,3);iw(266,i,i,1,1);port(i,1,5,i);}
    CHECK(omci_service_policy_build(&onu,&policy)==-ENOSPC);CHECK(!policy.ready && policy.routes==64);
#if !defined(__mips__) && !defined(HG1_PACKET_ADAPTER_TEST)
    luna_rx_binding_set(31, 261, true);
    diagnostic();
    diagnostic_receive_ready = false;
    luna_omci.onu=NULL;diagnostic();
#endif
    CHECK(omci_policy_select(&policy,&q,&p,&choice)==OMCI_POLICY_INVALID);
    CHECK(omci_service_policy_build(NULL,&policy)==-EINVAL);
    reset();policy_build();CHECK(!policy.routes);
}
#endif

static void number(unsigned n)
{
    char buf[16],*p=buf+sizeof(buf);*--p=0;
    do {*--p='0'+n%10;n/=10;} while(n);puts(p);
}
int main(void)
{
#if !defined(__mips__) && !defined(HG1_PACKET_ADAPTER_TEST)
    setbuf(stdout, NULL);
#endif
    identity_on_wire();
    fake_ok_compatibility();
    local_mib_edits();
    mapper_protocol();pool_and_veip();
#ifndef HG1_SERVICE_MODELS_ONLY
    typed_bridges();mapper_routes_and_stages();directions_and_multicast();
    policy_packets();wire_policy();policy_mapper_and_capacity();
#endif
    puts("Production OMCI service graph: PASS; assertions / exchanges / policy bytes:");
    number(checks);number(exchanges);number(sizeof(struct omci_service_policy));return 0;
}
