// SPDX-License-Identifier: GPL-2.0-or-later
/* Read-only inventory, unavailable values and exact snapshot bytes. No MMIO. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "gpon_omci_me.h"
#include "gpon_omci_mib.h"
#include "gpon_omci_huawei.h"
#include "gpon_omci_packet.h"

static struct omci_onu onu, before;
static struct gpon_mib_dump_entry entries[20000], baseline[20000];
static union {
    struct gpon_mib_profile p;
    u8 bytes[sizeof(struct gpon_mib_profile) + GPON_MIB_MAX_DATA];
} profile;
static u8 table[GPON_MIB_MAX_DATA], body[32];
static unsigned checks, count;
#define CHECK(x) do { checks++; assert(x); } while (0)

static void reset(void)
{
    omci_onu_init(&onu, (const u8 *)"TEST0000", 0);
    memset(&profile, 0, sizeof(profile));
    profile.p.version = GPON_MIB_ABI_VERSION;
}

static u64 entry_key(const struct gpon_mib_dump_entry *e)
{
    return (u64)e->class_id << 24 | (u32)e->instance << 8 | e->attribute;
}

static void enumerate(u16 cls, u8 batch)
{
    struct gpon_mib_dump view = {.class_filter = cls};
    count = 0;
    before = onu;
    do {
        view.count = batch;
        memset(view.entries, 0, sizeof(view.entries));
        omci_mib_dump_meta(&onu, &view);
        CHECK(view.count <= batch && count + view.count < 20000);
        for (unsigned i = 0; i < view.count; i++) {
            const struct gpon_mib_dump_entry *e = &view.entries[i];
            CHECK(e->class_id && (!cls || e->class_id == cls));
            CHECK(!e->reserved && e->attribute <= 16);
            if (count) CHECK(entry_key(&entries[count - 1]) < entry_key(e));
            entries[count++] = *e;
        }
        CHECK(!memcmp(&onu, &before, sizeof(onu)));
        if (view.status == GPON_MIB_DUMP_END) break;
        CHECK(view.count);
        view.after_class = entries[count - 1].class_id;
        view.after_instance = entries[count - 1].instance;
        view.after_attribute = entries[count - 1].attribute;
    } while (1);
}

static const struct gpon_mib_dump_entry *find(u16 cls, u16 inst, u8 attr)
{
    for (unsigned i = 0; i < count; i++)
        if (entries[i].class_id == cls && entries[i].instance == inst &&
            entries[i].attribute == attr) return &entries[i];
    return NULL;
}

static int freeze(u16 cls, u16 inst, u8 attr, u8 op, unsigned capacity,
                  struct gpon_mib_snapshot *snapshot)
{
    *snapshot = (struct gpon_mib_snapshot){.class_id = cls, .instance = inst,
                                         .attribute = attr, .op = op};
    before = onu;
    int rc = omci_mib_snapshot_copy(&onu, snapshot, table, capacity);
    CHECK(!memcmp(&onu, &before, sizeof(onu)));
    return rc;
}

static void cursors_and_opaque(void)
{
    struct gpon_mib_snapshot snap;
    const struct gpon_mib_dump_entry *e;
    unsigned n;
    reset();
    for (unsigned i = 0; i < sizeof(body); i++) body[i] = (u8)(i ^ 0xa7);
    CHECK(omci_store_put(&onu, 2000, 9, body, sizeof(body)));
    CHECK(omci_store_put(&onu, 65400, 7, body, sizeof(body)));
    CHECK(omci_store_put(&onu, 0, 5, body, sizeof(body)));
    enumerate(0, 64); n = count;
    memcpy(baseline, entries, count * sizeof(*entries));
    CHECK(!find(65530, 0, 0)); /* wildcard addressing is not declared inventory */
    e = find(2000, 9, 0);
    CHECK(e && (e->flags & GPON_MIB_INST_OPAQUE) && e->body_len == 32);
    CHECK(freeze(2000, 9, 0, GPON_MIB_SNAPSHOT_BODY, sizeof(table), &snap) == 0);
    CHECK(snap.total_len == 32 && snap.value_len == 32 && !memcmp(snap.value, body, 32));
    e = find(65400, 7, 0);
    CHECK(e && (e->flags & GPON_MIB_INST_VENDOR_POLICY) && !e->body_len);
    CHECK(freeze(65400, 7, 0, GPON_MIB_SNAPSHOT_BODY, sizeof(table), &snap) == -ENOENT);
    CHECK(freeze(0, 5, 0, GPON_MIB_SNAPSHOT_BODY, sizeof(table), &snap) == -EINVAL);
    for (unsigned batch = 1; batch <= 64; batch *= 2) {
        enumerate(0, batch);
        CHECK(count == n && !memcmp(entries, baseline, n * sizeof(*entries)));
    }
    /* A forged resume cursor cannot expose excluded class-zero entries. */
    struct gpon_mib_dump forged = {.after_instance = 5, .count = 64};
    omci_mib_dump_meta(&onu, &forged);
    for (unsigned i = 0; i < forged.count; i++) CHECK(forged.entries[i].class_id);
    enumerate(2000, 1); CHECK(count == 1);
}

static void unavailable_counter_and_override(void)
{
    const struct gpon_mib_dump_entry *e;
    struct gpon_mib_query query = {.class_id = 24, .instance = 7, .attribute = 3};
    reset();
    CHECK(omci_store_put(&onu, 24, 7, body, 4));
    enumerate(24, 1); e = find(24, 7, 3);
    CHECK(e && e->width == 4 && (e->flags & GPON_MIB_ATTR_UNAVAILABLE));
    omci_mib_query(&onu, &query); CHECK(query.result == OMCI_RC_ATTR_FAILED);
    profile.p.count = 1; profile.p.data_size = 4;
    profile.p.rules[0] = (struct gpon_mib_rule){.class_id = 24, .instance = 7,
        .attribute = 3, .action = GPON_MIB_VALUE, .length = 4};
    memcpy(profile.p.data, "\x01\x23\x45\x67", 4);
    CHECK(omci_mib_profile_valid(&profile.p, sizeof(profile.p) + 4));
    onu.mib_profile = &profile.p;
    enumerate(24, 1); e = find(24, 7, 3);
    CHECK(e && (e->flags & GPON_MIB_ATTR_RULE) && !(e->flags & GPON_MIB_ATTR_UNAVAILABLE));
    omci_mib_query(&onu, &query);
    CHECK(query.result == OMCI_RC_OK && !memcmp(query.value, profile.p.data, 4));
}

static void counted_and_retained_tables(void)
{
    const struct gpon_mib_dump_entry *e;
    struct gpon_mib_snapshot snap;
    reset();
    CHECK(omci_store_put(&onu, 309, 3, body, 0));
    enumerate(309, 7); e = find(309, 3, 7);
    CHECK(e && (e->flags & GPON_MIB_ATTR_COUNTED));
    CHECK(freeze(309, 3, 7, GPON_MIB_SNAPSHOT_TAKE, sizeof(table), &snap) == -EOPNOTSUPP);
    profile.p.count = 1; profile.p.data_size = 61;
    profile.p.rules[0] = (struct gpon_mib_rule){.class_id = 309, .instance = 3,
        .attribute = 7, .action = GPON_MIB_TABLE, .length = 61};
    for (unsigned i = 0; i < 61; i++) profile.p.data[i] = (u8)(i * 37);
    CHECK(omci_mib_profile_valid(&profile.p, sizeof(profile.p) + 61));
    onu.mib_profile = &profile.p;
    enumerate(309, 7); e = find(309, 3, 7);
    CHECK(e && (e->flags & GPON_MIB_ATTR_STORED) && (e->flags & GPON_MIB_ATTR_RULE));
    CHECK(!(e->flags & GPON_MIB_ATTR_COUNTED));
    CHECK(freeze(309, 3, 7, GPON_MIB_SNAPSHOT_TAKE, sizeof(table), &snap) == 0);
    CHECK(snap.total_len == 61 && !memcmp(table, profile.p.data, 61));
    CHECK(freeze(309, 3, 7, GPON_MIB_SNAPSHOT_TAKE, 60, &snap) == -EMSGSIZE);
    onu.mib_profile = NULL;
    const u8 association[] = {10, OMCI_VEIP_INST >> 8, OMCI_VEIP_INST & 0xff};
    u8 bytes[16]; u16 unsupported, failed;
    CHECK(omci_store_create(&onu, 171, 1, association, sizeof(association)));
    /* Create seeds three pass-through rows. Remove each through a valid Set
     * to exercise an empty retained table in a reachable protocol state. */
    for (unsigned i = 0; i < 3; i++) {
        CHECK(gpon_ext_vlan_nrow(&onu.vlan, 1) == 3 - i);
        memcpy(bytes, gpon_ext_vlan_raw(&onu.vlan, 1, 0), 8);
        memset(bytes + 8, 0xff, 8);
        CHECK(omci_me_set(&onu, 171, 1, OMCI_ATTR_BIT(6), bytes, 16,
                         &unsupported, &failed) == OMCI_RC_OK);
        CHECK(!unsupported && !failed);
    }
    CHECK(freeze(171, 1, 6, GPON_MIB_SNAPSHOT_TAKE, sizeof(table), &snap) == 0);
    CHECK(!snap.total_len && !snap.value_len);
    struct gpon_ext_vlan_row row = {.f_out_pri = 15, .f_in_pri = 8,
        .f_out_vid = 4096, .f_in_vid = 100, .t_remove = 1, .t_out_pri = 15,
        .t_in_pri = 8, .t_in_vid = 500, .t_in_tpid = 4};
    gpon_ext_vlan_row_encode(&row, bytes);
    CHECK(omci_me_set(&onu, 171, 1, OMCI_ATTR_BIT(6), bytes, 16, &unsupported, &failed) == OMCI_RC_OK);
    CHECK(!unsupported && !failed);
    CHECK(freeze(171, 1, 6, GPON_MIB_SNAPSHOT_TAKE, sizeof(table), &snap) == 0);
    CHECK(snap.total_len == 16 && !memcmp(table, bytes, 16));
}

static void maximum_table_and_masking(void)
{
    struct gpon_mib_snapshot snap;
    reset();
    profile.p.count = 2; profile.p.data_size = GPON_MIB_MAX_DATA;
    profile.p.rules[0] = (struct gpon_mib_rule){.class_id = 4048, .instance = 7,
        .action = GPON_MIB_PRESENT};
    profile.p.rules[1] = (struct gpon_mib_rule){.class_id = 4048, .instance = 7,
        .attribute = 4, .action = GPON_MIB_TABLE, .length = GPON_MIB_MAX_DATA};
    for (unsigned i = 0; i < GPON_MIB_MAX_DATA; i++) profile.p.data[i] = (u8)(i ^ (i >> 8));
    CHECK(omci_mib_profile_valid(&profile.p, sizeof(profile.p) + GPON_MIB_MAX_DATA));
    onu.mib_profile = &profile.p;
    enumerate(4048, 1); CHECK(count == 2 && find(4048, 7, 4));
    CHECK(freeze(4048, 7, 4, GPON_MIB_SNAPSHOT_TAKE, sizeof(table), &snap) == 0);
    CHECK(snap.total_len == GPON_MIB_MAX_DATA && !memcmp(table, profile.p.data, sizeof(table)));
    CHECK(freeze(4048, 7, 4, GPON_MIB_SNAPSHOT_TAKE, sizeof(table) - 1, &snap) == -EMSGSIZE);
    profile.p.rules[1].length = 0;
    profile.p.rules[1].action = GPON_MIB_HIDE;
    enumerate(4048, 1);
    CHECK(find(4048, 7, 4)->flags & GPON_MIB_ATTR_MASKED);
    CHECK(freeze(4048, 7, 4, GPON_MIB_SNAPSHOT_TAKE, sizeof(table), &snap) == -ENOENT);
    profile.p.rules[0].action = GPON_MIB_HIDE;
    enumerate(4048, 1);
    CHECK(count == 0); /* a HIDE rule alone does not create an instance */
    CHECK(omci_store_put(&onu, 4048, 7, body, sizeof(body)));
    enumerate(4048, 1);
    CHECK(count == 1 && (entries[0].flags & GPON_MIB_INST_MASKED) && !entries[0].known);
}

static void huawei_inventory(void)
{
    reset();
#ifdef CONFIG_OLT_HUAWEI
    static struct omci_huawei state;
    omci_onu_attach_huawei(&onu, &state, NULL);
    onu.farend = OMCI_FAREND_HUAWEI;
    enumerate(0, 7);
    const struct gpon_mib_dump_entry *e = find(370, 0x101, 0);
    CHECK(e && (e->flags & GPON_MIB_INST_HUAWEI));
    CHECK(!find(370, 0x102, 0));
#else
    enumerate(0, 7);
    for (unsigned i = 0; i < count; i++)
        if (!entries[i].attribute) CHECK(!(entries[i].flags & GPON_MIB_INST_HUAWEI));
#endif
}

int main(void)
{
    cursors_and_opaque();
    unavailable_counter_and_override();
    counted_and_retained_tables();
    maximum_table_and_masking();
    huawei_inventory();
    CHECK(checks > 1000);
    puts("MIB dump core: cursors, unavailable counters, local overrides, exact tables, masks, provenance and read purity passed.");
    return 0;
}
