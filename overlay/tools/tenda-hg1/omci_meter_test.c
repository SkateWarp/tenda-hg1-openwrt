/* SPDX-License-Identifier: GPL-2.0-only */
/* Baseline OLT frames, the local MIB profile and a complete meter poll.
 * The fixture supplies the confirmed service owners and the two physical
 * RTL9602C rate banks. The driver chooses the queue and performs the I/O. */
#define main unused_service_main
#include "omci_service_test.c"
#undef main

#define LUNA_SVC_N 60
static struct {
    struct { bool installed, rides_omcc; u16 gem, alloc; } armed;
} luna_data;
static bool luna_hg1 = true;
static u16 gpon_data_gem_port, luna_svc_gem[LUNA_SVC_N];
static u8 luna_data_qid, luna_svc_queue[LUNA_SVC_N];
static bool luna_svc_ready[LUNA_SVC_N], luna_svc_downstream[LUNA_SVC_N];

enum { QUEUES = 65, RATE_MASK = 0x3ffff, CIR_BASE = 0x2198, PIR_BASE = 0x229c };
static u32 regs[2 * QUEUES], previous[2 * QUEUES];
static unsigned int write_count, skipped;
static u32 dropped_reg, restore_reg;
static unsigned int restore_dropped;
static struct omci_meter meter;

static unsigned int word(u32 reg)
{
    CHECK(reg >= CIR_BASE && reg < PIR_BASE + 4 * QUEUES && !(reg % 4));
    return (reg - CIR_BASE) / 4;
}

static u32 pi_rd(u32 reg)
{
    return regs[word(reg)];
}

static void pi_field(u32 reg, unsigned int high, unsigned int low, u32 value)
{
    unsigned int i = word(reg);
    CHECK(high == 17 && low == 0 && !(value & ~RATE_MASK));
    write_count++;
    if (reg == dropped_reg && !skipped) {
        skipped++;
        return;
    }
    if (reg == restore_reg && value == 199 && skipped && !restore_dropped) {
        restore_dropped++;
        return;
    }
    regs[i] = (regs[i] & ~RATE_MASK) | value;
}

#include "meter_driver.inc"

static void apply_meter(unsigned int failed, unsigned int applied)
{
    struct omci_vlan_service svc;
    CHECK(!walk(64) && route_count == 1 && routes[0].gem_port == 500);
    omci_service_resource(&onu, &routes[0], &svc);
    omci_meters_apply(&meter, &svc, 1);
    CHECK(meter.failed == failed);
    CHECK(meter.applied == applied && !meter.owed);
}

static void rates(unsigned int queue, u32 cir, u32 pir)
{
    for (unsigned int i = 0; i < 2 * QUEUES; i++) {
        u32 value = previous[i];
        if (i == queue)
            value = (value & ~RATE_MASK) | cir;
        if (i == QUEUES + queue)
            value = (value & ~RATE_MASK) | pir;
        CHECK(regs[i] == value);
    }
}

static void encode_rate(u8 *out, u32 bytes_per_second)
{
    out[0] = bytes_per_second >> 24;
    out[1] = bytes_per_second >> 16;
    out[2] = bytes_per_second >> 8;
    out[3] = bytes_per_second;
}

static void reset_meter(void)
{
    for (unsigned int i = 0; i < 2 * QUEUES; i++)
        regs[i] = 0xa5800000u | i;
    memcpy(previous, regs, sizeof(regs));
    dropped_reg = skipped = write_count = 0;
    restore_reg = restore_dropped = 0;
    CHECK(!omci_meter_init(&meter, &luna_meter_ops, NULL));
}

static void chain(bool auxiliary, bool veip)
{
    const u8 reference[2] = {0, 5};
    u8 body[20] = {0}, pair[8];
    unsigned int queue = auxiliary ? 63 : 32;
    static union {
        struct gpon_mib_profile profile;
        u8 storage[sizeof(struct gpon_mib_profile) + 4];
    } zero;

    reset_meter();
    memset(luna_svc_ready, 0, sizeof(luna_svc_ready));
    memset(luna_svc_downstream, 0, sizeof(luna_svc_downstream));
    luna_svc_gem[12] = 500;
    luna_svc_ready[12] = auxiliary;
    luna_svc_queue[12] = queue;
    luna_data.armed.installed = !auxiliary;
    luna_data.armed.rides_omcc = false;
    gpon_data_gem_port = 500;
    luna_data_qid = queue;
    simple(veip);
    encode_rate(body, 100000);
    encode_rate(body + 4, 200000);
    create(280, 5, body, sizeof(body));
    set(268, 1, OMCI_ATTR_BIT(5), reference, sizeof(reference), OMCI_RC_OK);
    apply_meter(0, 2);
    rates(queue, 99, 199);

    memset(&zero, 0, sizeof(zero));
    zero.profile.version = GPON_MIB_ABI_VERSION;
    zero.profile.count = 1;
    zero.profile.data_size = 4;
    zero.profile.rules[0] = (struct gpon_mib_rule) {
        .class_id = 280, .instance = 5, .attribute = 2,
        .action = GPON_MIB_VALUE, .length = 4
    };
    CHECK(omci_mib_profile_valid(&zero.profile, sizeof(zero.profile) + 4));
    onu.mib_profile = &zero.profile;
    get(280, 5, OMCI_ATTR_BIT(2));
    CHECK(!memcmp(response + 11, zero.profile.data, 4));
    apply_meter(0, 2);
    rates(queue, 99, RATE_MASK);
    onu.mib_profile = NULL;
    get(280, 5, OMCI_ATTR_BIT(2));
    CHECK(!memcmp(response + 11, body + 4, 4));
    apply_meter(0, 2);
    rates(queue, 99, 199);

    /* Change both rates so that losing either write cannot pass by
     * coincidence. A later poll must apply the same OLT state on its own. */
    for (unsigned int field = 0; field < 2; field++) {
        encode_rate(pair, 300000);
        encode_rate(pair + 4, 400000);
        set(280, 5, OMCI_ATTR_BIT(1) | OMCI_ATTR_BIT(2), pair, sizeof(pair), OMCI_RC_OK);
        dropped_reg = (field ? PIR_BASE : CIR_BASE) + 4 * queue;
        skipped = 0;
        apply_meter(1, 1); /* The downstream half has no requested meter. */
        CHECK(skipped == 1);
        rates(queue, 99, 199);
        dropped_reg = 0;
        apply_meter(0, 2);
        rates(queue, 299, 399);
        set(280, 5, OMCI_ATTR_BIT(1) | OMCI_ATTR_BIT(2), body, sizeof(pair), OMCI_RC_OK);
        apply_meter(0, 2);
        rates(queue, 99, 199);
    }
    /* If a register also refuses the compensating write, failed status
     * persists. Reconciliation uses the actual pair, including the half
     * that already matches, and succeeds only when both fields match. */
    set(280, 5, OMCI_ATTR_BIT(1) | OMCI_ATTR_BIT(2), pair, sizeof(pair), OMCI_RC_OK);
    dropped_reg = CIR_BASE + 4 * queue;
    restore_reg = PIR_BASE + 4 * queue;
    skipped = 0;
    apply_meter(1, 1);
    CHECK(skipped == 1 && restore_dropped == 1);
    rates(queue, 99, 399);
    dropped_reg = restore_reg = 0;
    apply_meter(0, 2);
    rates(queue, 299, 399);
    unsigned int before = write_count;
    apply_meter(0, 2);
    CHECK(write_count == before);

    /* The OLT can update its row while the local PIR is still overridden.
     * Reverting selects the most recent OLT intent, including rounding. */
    onu.mib_profile = &zero.profile;
    encode_rate(pair, 0);
    encode_rate(pair + 4, 201001);
    set(280, 5, OMCI_ATTR_BIT(1) | OMCI_ATTR_BIT(2), pair, sizeof(pair), OMCI_RC_OK);
    apply_meter(0, 2);
    rates(queue, 0, RATE_MASK);
    onu.mib_profile = NULL;
    apply_meter(0, 2);
    rates(queue, 0, 201);
    before = write_count;
    if (auxiliary)
        luna_svc_downstream[12] = true;
    else {
        luna_data.armed.rides_omcc = true;
        luna_data_qid = 64;
    }
    apply_meter(1, 1);
    CHECK(write_count == before);
    rates(queue, 0, 201);
}

/* A primary GEM selected directly from class 268 needs its meter even
 * when the legacy ME 84 service walk has no rows. */
static void primary_without_filter(bool veip)
{
    const unsigned int qid = 32;
    const u8 alloc[2] = {0, 42}, reference[2] = {0, 5}, clear[2] = {0, 0};
    struct omci_data_binding binding;
    struct omci_vlan_service svc[2] = {};
    u8 body[20] = {};
    unsigned int count, before;
    bool primary;

    reset_meter();
    simple(veip);
    set(262, 0x8001, OMCI_ATTR_BIT(1), alloc, sizeof(alloc), OMCI_RC_OK);
    encode_rate(body, 100000);
    encode_rate(body + 4, 200000);
    create(280, 5, body, sizeof(body));
    set(268, 1, OMCI_ATTR_BIT(5), reference, sizeof(reference), OMCI_RC_OK);
    omci_data_binding_snapshot(&onu, 0, 0x0fff, &binding);
    CHECK(binding.gem_present && binding.alloc_known && binding.gem_port == 500);
    CHECK(binding.gem_inst == 1 && binding.alloc_id == 42);
    count = omci_vlan_services(&onu, 0, 0x0fff, svc, 1);
    CHECK(!count);

    /* With the original legacy-filter dispatch no register is touched. */
    omci_meters_apply(&meter, svc, count);
    CHECK(!write_count && !meter.applied);

    luna_data.armed.installed = true;
    luna_data.armed.rides_omcc = false;
    luna_data.armed.gem = 500;
    luna_data.armed.alloc = 42;
    gpon_data_gem_port = 500;
    luna_data_qid = qid;
    primary = luna_hg1_append_primary_meter(&onu, &binding, svc, count);
    CHECK(primary && svc[0].td_us_set && svc[0].td_us.pir == 200000);
    CHECK(luna_hg1_meter_count(svc, count, primary, false) == 0);
    luna_data.armed.installed = false;
    CHECK(luna_hg1_meter_count(svc, count, primary, true) == 0);
    luna_data.armed.installed = true;
    luna_data.armed.alloc = 43;
    CHECK(luna_hg1_meter_count(svc, count, primary, true) == 0);
    luna_data.armed.alloc = 42;
    luna_data.armed.gem = 501;
    CHECK(luna_hg1_meter_count(svc, count, primary, true) == 0);
    luna_data.armed.gem = 500;
    gpon_data_gem_port = 499;
    CHECK(luna_hg1_meter_count(svc, count, primary, true) == 0);
    gpon_data_gem_port = 500;
    CHECK(luna_hg1_meter_count(svc, count, primary, true) == 1);
    CHECK(!luna_hg1_append_primary_meter(&onu, &binding, svc, 1));

    luna_data.armed.rides_omcc = true;
    omci_meters_apply(&meter, svc, 1);
    CHECK(meter.failed == 1 && !write_count);
    luna_data.armed.rides_omcc = false;
    omci_meters_apply(&meter, svc, luna_hg1_meter_count(svc, count, primary, true));
    CHECK(!meter.failed);
    rates(qid, 99, 199);

    /* A descriptor withdrawal on an owner that stays live lifts its caps. */
    set(268, 1, OMCI_ATTR_BIT(5), clear, sizeof(clear), OMCI_RC_OK);
    primary = luna_hg1_append_primary_meter(&onu, &binding, svc, count);
    CHECK(primary && !svc[0].td_us_set);
    omci_meters_apply(&meter, svc, luna_hg1_meter_count(svc, count, primary, true));
    CHECK(!meter.failed);
    rates(qid, 0, RATE_MASK);

    before = write_count;
    binding.gem_present = false;
    CHECK(!luna_hg1_append_primary_meter(&onu, &binding, svc, count));
    CHECK(luna_hg1_meter_count(svc, count, false, true) == 0);
    CHECK(write_count == before);
}

static unsigned int upload_count(void)
{
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
    exchange();
    return be16(response + 8);
}

static void check_uploaded_meter(unsigned int original_count, u8 type)
{
    CHECK(upload_count() == original_count + 1);
    message(OMCI_MT_MIB_UPLOAD_NX, OMCI_ME_ONU_DATA, 0);
    omci_put_be16(request + 8, original_count);
    exchange();
    CHECK(be16(response + 8) == 280 && be16(response + 10) == 5);
    CHECK(be16(response + 12) == 0xff00 && response[14 + 19] == type);
}

static void meter_attribute_access(void)
{
    const u16 type = OMCI_ATTR_BIT(8), scale = OMCI_ATTR_BIT(9);
    const u8 replacement = 2;
    u8 body[20] = {0}, mds;
    unsigned int initial;
    static union {
        struct gpon_mib_profile profile;
        u8 storage[sizeof(struct gpon_mib_profile) + 1];
    } local;

    reset();
    onu.mds_adapt = false;
    CHECK(!onu.id.fake_ok);
    initial = upload_count();
    body[19] = 1;
    create(280, 5, body, sizeof(body));
    mds = onu.mds;
    get(280, 5, type);
    CHECK(be16(response + 9) == type && response[11] == 1);
    check_uploaded_meter(initial, 1);

    /* Type is readable and set on creation. A standalone Set cannot
     * modify the field or change the data-sync counter. */
    set(280, 5, type, &replacement, 1, OMCI_RC_ATTR_FAILED);
    CHECK(!be16(response + 9) && be16(response + 11) == type);
    CHECK(onu.mds == mds && onu.store_n == 1);
    get(280, 5, type);
    CHECK(response[11] == 1);
    check_uploaded_meter(initial, 1);

    set(280, 5, scale, &replacement, 1, OMCI_RC_ATTR_FAILED);
    CHECK(be16(response + 9) == scale && !be16(response + 11));
    message(OMCI_MT_GET, 280, 5);
    omci_put_be16(request + 8, scale);
    exchange();
    CHECK(response[8] == OMCI_RC_ATTR_FAILED && !be16(response + 9));
    CHECK(be16(response + 36) == scale && !be16(response + 38));

    CHECK(omci_id_set_str(&onu.id, OMCI_ID_FAKE_OK, "1"));
    message(OMCI_MT_SET, 280, 5);
    omci_put_be16(request + 8, type);
    request[10] = replacement;
    exchange();
    CHECK(response[8] == OMCI_RC_OK && accepted.kind == OMCI_ACCEPT_NONE);
    CHECK(!be16(response + 9) && !be16(response + 11) && onu.fake_ok_replies == 1);
    message(OMCI_MT_GET, 280, 5);
    omci_put_be16(request + 8, scale);
    exchange();
    CHECK(response[8] == OMCI_RC_OK && !be16(response + 9) && !be16(response + 36));
    CHECK(onu.fake_ok_replies == 2 && onu.mds == mds && onu.store_n == 1);
    CHECK(omci_id_set_str(&onu.id, OMCI_ID_FAKE_OK, "0"));

    /* A deliberately installed local rule changes the effective MIB view.
     * Removing it exposes the original data created by the OLT. */
    local.profile.version = GPON_MIB_ABI_VERSION;
    local.profile.count = local.profile.data_size = 1;
    local.profile.rules[0] = (struct gpon_mib_rule) {
        .class_id = 280, .instance = 5, .attribute = 8, .action = GPON_MIB_VALUE, .length = 1
    };
    local.profile.data[0] = replacement;
    CHECK(omci_mib_profile_valid(&local.profile, sizeof(local.profile) + 1));
    onu.mib_profile = &local.profile;
    get(280, 5, type);
    CHECK(response[11] == replacement);
    /* Upload keeps the other seven native attributes in their original
     * row and returns a separate row for the overridden scalar. */
    CHECK(upload_count() == initial + 2);
    message(OMCI_MT_MIB_UPLOAD_NX, OMCI_ME_ONU_DATA, 0);
    omci_put_be16(request + 8, initial);
    exchange();
    CHECK(be16(response + 8) == 280 && be16(response + 10) == 5);
    CHECK(be16(response + 12) == 0xfe00);
    message(OMCI_MT_MIB_UPLOAD_NX, OMCI_ME_ONU_DATA, 0);
    omci_put_be16(request + 8, initial + 1);
    exchange();
    CHECK(be16(response + 8) == 280 && be16(response + 10) == 5);
    CHECK(be16(response + 12) == type && response[14] == replacement);
    onu.mib_profile = NULL;
    get(280, 5, type);
    CHECK(response[11] == 1);
    check_uploaded_meter(initial, 1);
    CHECK(onu.mds == mds && onu.store_n == 1);
}

int main(void)
{
    meter_attribute_access();
    primary_without_filter(false);
    primary_without_filter(true);
    for (unsigned int aux = 0; aux < 2; aux++)
        for (unsigned int veip = 0; veip < 2; veip++)
            chain(aux, veip);
    puts("OMCI upstream meter: PASS. Assertions and validated OMCI exchanges:");
    number(checks);
    number(exchanges);
    return 0;
}
