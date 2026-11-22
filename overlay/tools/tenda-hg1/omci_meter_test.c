/* SPDX-License-Identifier: GPL-2.0-only */
/* Baseline OLT frames, the local MIB profile and a complete meter poll.
 * The fixture supplies the confirmed service owners and the two physical
 * RTL9602C rate banks. The driver chooses the queue and performs the I/O. */
#define main unused_service_main
#include "omci_service_test.c"
#undef main

#define LUNA_SVC_N 60
static struct { struct { bool installed, rides_omcc; } armed; } luna_data;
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

static void chain(bool auxiliary, bool veip)
{
    const u8 reference[2] = {0, 5};
    u8 body[20] = {0}, pair[8];
    unsigned int queue = auxiliary ? 63 : 32;
    static union {
        struct gpon_mib_profile profile;
        u8 storage[sizeof(struct gpon_mib_profile) + 4];
    } zero;

    for (unsigned int i = 0; i < 2 * QUEUES; i++)
        regs[i] = 0xa5800000u | i;
    memcpy(previous, regs, sizeof(regs));
    dropped_reg = skipped = write_count = 0;
    restore_reg = restore_dropped = 0;
    memset(luna_svc_ready, 0, sizeof(luna_svc_ready));
    memset(luna_svc_downstream, 0, sizeof(luna_svc_downstream));
    luna_svc_gem[12] = 500;
    luna_svc_ready[12] = auxiliary;
    luna_svc_queue[12] = queue;
    luna_data.armed.installed = !auxiliary;
    luna_data.armed.rides_omcc = false;
    gpon_data_gem_port = 500;
    luna_data_qid = queue;
    CHECK(!omci_meter_init(&meter, &luna_meter_ops, NULL));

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

int main(void)
{
    for (unsigned int aux = 0; aux < 2; aux++)
        for (unsigned int veip = 0; veip < 2; veip++)
            chain(aux, veip);
    puts("OMCI upstream meter: PASS. Assertions and validated OMCI exchanges:");
    number(checks);
    number(exchanges);
    return 0;
}
