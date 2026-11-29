/* SPDX-License-Identifier: GPL-2.0-only */
/* Production OMCI messages and ME storage; no MMIO, fake OLT, or packet hook. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gpon_omci_me.h"
#include "gpon_omci_mib.h"

static struct omci_onu onu;
static struct gpon_vlan_model before_vlan;
static u8 request[OMCI_LEN], response[OMCI_LEN];
static struct omci_accepted accepted;
/* QEMU 4.2's ELF loader faults on an unaligned BSS-only LOAD with zero file
 * size. A nonzero starting transaction ID supplies ordinary initialized data
 * without changing the production sources or the request semantics. */
static u16 tid = 0x0100;
static unsigned int exchanges, checks;
#define CHECK(x) do { checks++; assert(x); } while (0)

/* Independent octets from the G.988 9.3.13 default-filter field layout. */
static const u8 defaults[3][16] = {
    {0xe8,0,0,0, 0xe8,0,0,0, 0,0x0f,0,0, 0,0x0f,0,0},
    {0xf8,0,0,0, 0xe8,0,0,0, 0,0x0f,0,0, 0,0x0f,0,0},
    {0xf8,0,0,0, 0xf8,0,0,0, 0,0x0f,0,0, 0,0x0f,0,0},
};

static u16 be16(const u8 *p) { return (u16)p[0] << 8 | p[1]; }
static u32 be32(const u8 *p) { return (u32)be16(p) << 16 | be16(p + 2); }

static void message(u8 type, u16 cls, u16 inst)
{
    memset(request, 0, sizeof(request));
    omci_put_be16(request, ++tid);
    request[2] = 0x40 | type;
    request[3] = 0x0a;
    omci_put_be16(request + 4, cls);
    omci_put_be16(request + 6, inst);
}

static void exchange(void)
{
    omci_finalize(request);
    CHECK(omci_onu_input_ex(&onu, request, OMCI_LEN, response, &accepted) == OMCI_LEN);
    exchanges++;
    CHECK(omci_mic_ok(response, OMCI_LEN));
    CHECK(!memcmp(request, response, 2));
    CHECK(response[2] == ((request[2] & 0x1f) | 0x20));
    CHECK(!memcmp(request + 3, response + 3, 5));
}

static void reset(void)
{
    omci_mib_upload_clear(&onu);
    omci_onu_init(&onu, (const u8 *)"TEST0000", 0);
    CHECK(onu.store_n == 0);
}

static void create(u16 inst, u8 assoc, u16 ptr, u8 rc)
{
    message(OMCI_MT_CREATE, OMCI_ME_EXT_VLAN, inst);
    request[8] = assoc;
    omci_put_be16(request + 9, ptr);
    exchange();
    CHECK(response[8] == rc);
    CHECK(accepted.kind == (rc == OMCI_RC_OK ? OMCI_ACCEPT_CONFIG : OMCI_ACCEPT_NONE));
    CHECK(be16(response + 9) == (rc == OMCI_RC_PARAM_ERROR ? OMCI_ATTR_BIT(1) : 0));
    CHECK(!be16(response + 11));
}

static void get(u16 inst, u16 mask)
{
    message(OMCI_MT_GET, OMCI_ME_EXT_VLAN, inst);
    omci_put_be16(request + 8, mask);
    exchange();
    CHECK(response[8] == OMCI_RC_OK);
    CHECK(be16(response + 9) == mask);
    CHECK(accepted.kind == OMCI_ACCEPT_NONE);
}

static void set(u16 inst, u16 mask, const u8 *bytes, unsigned int len, u8 rc)
{
    CHECK(len <= 30);
    message(OMCI_MT_SET, OMCI_ME_EXT_VLAN, inst);
    omci_put_be16(request + 8, mask);
    memcpy(request + 10, bytes, len);
    exchange();
    CHECK(response[8] == rc);
    CHECK(accepted.kind == (rc == OMCI_RC_OK ? OMCI_ACCEPT_CONFIG : OMCI_ACCEPT_NONE));
    if (rc == OMCI_RC_OK) {
        CHECK(accepted.applied_mask == mask);
        CHECK(!be16(response + 9) && !be16(response + 11));
    }
}

static struct gpon_ext_vlan_row row_for_vid(u16 vid)
{
    struct gpon_ext_vlan_row r = {
        .f_out_pri = 15, .f_out_vid = 4096,
        .f_in_pri = 8, .f_in_vid = vid, .f_in_tpid = 4,
        .t_remove = 1, .t_out_pri = 15,
        .t_in_pri = 0, .t_in_vid = 500, .t_in_tpid = 4,
    };
    return r;
}

static void write_row(u16 inst, const struct gpon_ext_vlan_row *r, u8 rc)
{
    u8 raw[16];
    gpon_ext_vlan_row_encode(r, raw);
    set(inst, OMCI_ATTR_BIT(6), raw, sizeof(raw), rc);
}

static void model_semantics(void)
{
    struct gpon_ext_vlan_row r, bad;
    struct gpon_vlan_rule rule;
    /* Single-tag filter: VID 500, 8100, PPPoE plus extended criterion 1;
     * remove one tag, copy its PCP/VID/TPID into one new tag. */
    const u8 raw[16] = {0xf8,0,0,0, 0x80,0xfa,0x40,0x12,
                        0x40,0x0f,0,0, 0,8,0x80,0};
    u8 encoded[16], map[24];
    unsigned int i, j;

    gpon_ext_vlan_row_decode(raw, &r);
    CHECK(r.f_out_pri == 15 && r.f_out_vid == 4096);
    CHECK(r.f_in_pri == 8 && r.f_in_vid == 500 && r.f_in_tpid == 4);
    CHECK(r.f_ethertype == 2 && r.f_extended == 1);
    CHECK(r.t_remove == 1 && r.t_out_pri == 15);
    CHECK(r.t_in_pri == 8 && r.t_in_vid == 4096 && r.t_in_tpid == 0);
    gpon_ext_vlan_row_encode(&r, encoded);
    CHECK(!memcmp(raw, encoded, 16));
    CHECK(gpon_ext_vlan_decide(&r, 0x88a8, &rule));
    CHECK(rule.f.ethertype == 0x8863 && rule.f.ethertype_alt == 0x8864);
    CHECK(rule.f.extended == 1);
    CHECK(rule.t.inner.pri_act == GPON_VLAN_PRI_FROM_INNER);
    CHECK(rule.t.inner.vid_act == GPON_VLAN_VID_FROM_INNER);
    CHECK(gpon_vlan_tags_matched(&rule.f) == 1);
    CHECK(gpon_vlan_etype_matches(2, 0x8863));
    CHECK(gpon_vlan_etype_matches(2, 0x8864));
    CHECK(!gpon_vlan_etype_matches(2, 0x888e));
    CHECK(gpon_vlan_etype_matches(5, 0x888e));
    CHECK(!gpon_vlan_etype_matches(5, 0x8864));
    CHECK(!gpon_vlan_etype_matches(6, 0));
    CHECK(gpon_vlan_etype_matches(0, 0x1234));

    for (i = 0; i < 3; i++) {
        gpon_ext_vlan_row_decode(defaults[i], &r);
        CHECK(gpon_ext_vlan_row_is_default(&r));
        CHECK(gpon_ext_vlan_decide(&r, 0x8100, &rule));
        CHECK(gpon_vlan_tags_matched(&rule.f) == 2 - i);
        CHECK(!rule.t.discard && !rule.t.remove && !rule.t.outer.written && !rule.t.inner.written);
        r.t_remove = 3;
        CHECK(gpon_ext_vlan_row_is_default(&r));
        CHECK(gpon_ext_vlan_decide(&r, 0x8100, &rule));
        CHECK(rule.t.discard && gpon_vlan_tags_matched(&rule.f) == 2 - i);
    }

    r = row_for_vid(100);
    for (i = 0; i < 16; i++) {
        bad = r; bad.f_in_pri = i;
        CHECK(gpon_ext_vlan_decide(&bad, 0x8100, &rule) == (i <= 8 || i == 14));
        bad = r; bad.t_in_pri = i;
        CHECK(gpon_ext_vlan_decide(&bad, 0x8100, &rule) == ((i <= 10 && i != 9) || i == 15));
    }
    for (i = 0; i < 8; i++) {
        bad = r; bad.f_in_tpid = i;
        CHECK(gpon_ext_vlan_decide(&bad, 0x8100, &rule) == (i == 0 || i >= 4));
        bad = r; bad.t_in_tpid = i;
        CHECK(gpon_ext_vlan_decide(&bad, 0x8100, &rule) == (i == 0 || i == 2 || i == 4 || i >= 6));
    }
    for (i = 6; i < 16; i++) {
        bad = r; bad.f_ethertype = i;
        CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    }
    for (i = 3; i < 256; i++) {
        bad = r; bad.f_extended = i;
        gpon_ext_vlan_row_encode(&bad, encoded);
        gpon_ext_vlan_row_decode(encoded, &bad);
        CHECK(bad.f_extended == i);
        CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    }
    bad = r; bad.t_in_vid = 4095;
    CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    bad.t_in_vid = 4098;
    CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    bad = r; bad.f_in_vid = 4095;
    CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    bad.f_in_vid = 4097;
    CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    bad = r; bad.t_remove = 2;
    CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    bad = r; bad.t_in_pri = 9;
    CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    bad = r; bad.t_in_vid = 4097;
    CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    bad = r; bad.t_out_pri = 0; bad.t_out_tpid = 4; bad.t_in_pri = 15;
    CHECK(!gpon_ext_vlan_decide(&bad, 0x8100, &rule));
    bad = r; bad.f_out_vid = 8191; bad.f_out_tpid = 3;
    CHECK(gpon_ext_vlan_decide(&bad, 0x8100, &rule)); /* ignored absent tag */
    bad = r; bad.t_in_pri = 15; bad.t_in_vid = 8191; bad.t_in_tpid = 5;
    CHECK(gpon_ext_vlan_decide(&bad, 0x8100, &rule)); /* ignored unwritten tag */
    bad = r; bad.t_remove = 3; bad.t_in_pri = 13;
    CHECK(gpon_ext_vlan_decide(&bad, 0x8100, &rule)); /* discard ignores treatment */
    /* A double-tag rule can legitimately copy either received tag. */
    bad = r; bad.f_out_pri = 8; bad.t_in_pri = 9; bad.t_in_vid = 4097; bad.t_in_tpid = 1;
    CHECK(gpon_ext_vlan_decide(&bad, 0x88a8, &rule));

    /* A repeating 0..7 pattern packed independently into 24-bit groups. */
    for (i = 0; i < 24; i += 3) { map[i] = 0x05; map[i+1] = 0x39; map[i+2] = 0x77; }
    for (i = 0; i < 64; i++) CHECK(gpon_vlan_dscp_pbit(map, i) == i % 8);
    CHECK(gpon_vlan_dscp_pbit(map, 64) == 0);
    /* Every mapping bit, including byte and final-buffer boundaries. */
    for (i = 0; i < 192; i++) {
        memset(map, 0, sizeof(map)); map[i / 8] = 1u << (7 - i % 8);
        for (j = 0; j < 64; j++)
            CHECK(gpon_vlan_dscp_pbit(map, j) == (j == i / 3 ? 1u << (2 - i % 3) : 0));
    }
}

static void defaults_create_and_capacity(void)
{
    unsigned int i, j;
    u8 saved[32], val[3] = {0x88, 0xa8, 9};
    u8 old_mds;
    reset();
    for (i = 0; i < GPON_EXT_VLAN_MAX; i++) {
        create(i + 1, i & 1 ? 2 : 10, 0x101 + i, OMCI_RC_OK);
        CHECK(gpon_ext_vlan_nrow(&onu.vlan, i + 1) == 3);
        for (j = 0; j < 3; j++)
            CHECK(!memcmp(gpon_ext_vlan_raw(&onu.vlan, i + 1, j), defaults[j], 16));
        get(i + 1, OMCI_ATTR_BIT(2));
        CHECK(be16(response + 11) == GPON_EXT_VLAN_ROWS);
        get(i + 1, OMCI_ATTR_BIT(6));
        CHECK(be32(response + 11) == 48);
        get(i + 1, OMCI_ATTR_BIT(8));
        for (j = 0; j < 24; j++) CHECK(response[11 + j] == 0);
    }
    old_mds = onu.mds;
    before_vlan = onu.vlan;
    create(100, 10, 0x101, OMCI_RC_PROCESSING_ERROR);
    CHECK(!omci_store_find(&onu, OMCI_ME_EXT_VLAN, 100));
    CHECK(onu.store_n == GPON_EXT_VLAN_MAX && onu.mds == old_mds);
    CHECK(!memcmp(&onu.vlan, &before_vlan, sizeof(before_vlan)));
    create(1, 10, 0x101, OMCI_RC_INST_EXISTS);
    CHECK(onu.mds == old_mds);
    memcpy(saved, omci_store_find(&onu, OMCI_ME_EXT_VLAN, 1)->body, sizeof(saved));
    set(1, OMCI_ATTR_BIT(3) | OMCI_ATTR_BIT(5), val, 3, OMCI_RC_ATTR_FAILED);
    CHECK(be16(response + 11) == (OMCI_ATTR_BIT(3) | OMCI_ATTR_BIT(5)));
    CHECK(!memcmp(saved, omci_store_find(&onu, OMCI_ME_EXT_VLAN, 1)->body, sizeof(saved)));
    CHECK(onu.mds == old_mds);

    message(OMCI_MT_DELETE, OMCI_ME_EXT_VLAN, 1); exchange();
    CHECK(response[8] == OMCI_RC_OK);
    CHECK(!gpon_ext_vlan_find(&onu.vlan, 1));
    create(100, 2, 0x104, OMCI_RC_OK);
    CHECK(gpon_ext_vlan_nrow(&onu.vlan, 100) == 3);
    /* Invalid association has no side effects, even with room available. */
    reset();
    create(1, 8, 0x101, OMCI_RC_PARAM_ERROR);
    create(1, 13, 0x101, OMCI_RC_PARAM_ERROR);
    CHECK(onu.store_n == 0 && onu.mds == 0);
    CHECK(!gpon_ext_vlan_find(&onu.vlan, 1));
    CHECK(!omci_store_create(&onu, OMCI_ME_EXT_VLAN, 1, val, 2));
    CHECK(!gpon_ext_vlan_find(&onu.vlan, 1));
    /* Exhaust the generic ME store, not the independent table pool. */
    for (i = 0; i < OMCI_STORE_MAX; i++)
        CHECK(omci_store_put(&onu, 84, i, NULL, 0));
    create(1, 10, 0x101, OMCI_RC_PROCESSING_ERROR);
    CHECK(!gpon_ext_vlan_find(&onu.vlan, 1));
}

static unsigned int installed, defaults_seen;
static int capture(void *ctx, const struct gpon_vlan_rule *r)
{
    (void)ctx;
    CHECK(r->me_inst == 1 && r->assoc_type == 10 && r->assoc_ptr == 0x101);
    if (r->f.is_default) defaults_seen++;
    else CHECK(defaults_seen == 0);
    installed++;
    return 0;
}

static void table_transactions(void)
{
    struct gpon_ext_vlan_row r;
    struct gpon_ext_vlan_inst *e;
    struct gpon_vlan_inst_attrs attrs = { .assoc_type = 10, .assoc_ptr = 0x101, .in_tpid = 0x8100 };
    struct gpon_vlan_commit_result result;
    const struct gpon_vlan_ops ops = { .rule_install = capture };
    u8 saved[32], values[18], raw[16], prior_response[48], old_mds;
    u8 downloaded[GPON_EXT_VLAN_ROWS * 16];
    unsigned int i, j, len, off;
    reset(); create(1, 10, 0x101, OMCI_RC_OK); create(2, 2, 0x102, OMCI_RC_OK);
    /* Descending insertion must be returned in ascending key order. */
    for (i = GPON_EXT_VLAN_ROWS - 3; i; i--) {
        r = row_for_vid(i); write_row(1, &r, OMCI_RC_OK);
    }
    e = gpon_ext_vlan_find(&onu.vlan, 1);
    CHECK(e->nrow == GPON_EXT_VLAN_ROWS);
    for (i = 1; i < e->nrow; i++) CHECK(memcmp(e->row[i-1], e->row[i], 8) < 0);
    CHECK(gpon_ext_vlan_nrow(&onu.vlan, 2) == 3);
    before_vlan = onu.vlan; old_mds = onu.mds;
    memcpy(saved, omci_store_find(&onu, OMCI_ME_EXT_VLAN, 1)->body, sizeof(saved));
    values[0] = 0x88; values[1] = 0xa8;
    r = row_for_vid(1000); gpon_ext_vlan_row_encode(&r, values + 2);
    set(1, OMCI_ATTR_BIT(3) | OMCI_ATTR_BIT(6), values, 18, OMCI_RC_ATTR_FAILED);
    CHECK(!be16(response + 9));
    CHECK(be16(response + 11) == (OMCI_ATTR_BIT(3) | OMCI_ATTR_BIT(6)));
    CHECK(onu.mds == old_mds && !memcmp(&before_vlan, &onu.vlan, sizeof(before_vlan)));
    CHECK(!memcmp(saved, omci_store_find(&onu, OMCI_ME_EXT_VLAN, 1)->body, sizeof(saved)));
    /* Existing-key replacement is allowed when no free row remains. */
    r = row_for_vid(1); r.t_in_vid = 900; write_row(1, &r, OMCI_RC_OK);
    CHECK(e->nrow == GPON_EXT_VLAN_ROWS);
    old_mds = onu.mds; memcpy(prior_response, response, sizeof(response));
    exchange();
    CHECK(accepted.kind == OMCI_ACCEPT_NONE && onu.mds == old_mds);
    CHECK(!memcmp(prior_response, response, sizeof(response)));
    CHECK(onu.dup_replay == 1);
    /* Updating a default changes its treatment, not its fallback position. */
    memcpy(raw, defaults[0], 16); raw[8] = 0xc0;
    set(1, OMCI_ATTR_BIT(6), raw, 16, OMCI_RC_OK);
    installed = defaults_seen = 0;
    gpon_vlan_commit_inst(&onu.vlan, &ops, NULL, 1, &attrs, &result);
    CHECK(installed == GPON_EXT_VLAN_ROWS && defaults_seen == 3);
    CHECK(result.installed == GPON_EXT_VLAN_ROWS && !result.failed && !result.undecided);
    /* Get/Get Next spans row boundaries in 29-octet baseline chunks. */
    get(1, OMCI_ATTR_BIT(6)); len = be32(response + 11);
    CHECK(len == sizeof(downloaded));
    memset(downloaded, 0xaa, sizeof(downloaded));
    for (i = 0, off = 0; off < len; i++, off += OMCI_TBL_CHUNK) {
        message(OMCI_MT_GET_NEXT, OMCI_ME_EXT_VLAN, 1);
        omci_put_be16(request + 8, OMCI_ATTR_BIT(6)); omci_put_be16(request + 10, i);
        exchange(); CHECK(response[8] == OMCI_RC_OK);
        CHECK(be16(response + 9) == OMCI_ATTR_BIT(6));
        for (j = 0; j < OMCI_TBL_CHUNK && off + j < len; j++) downloaded[off+j] = response[11+j];
        for (; j < OMCI_TBL_CHUNK; j++) CHECK(response[11+j] == 0);
    }
    CHECK(!memcmp(downloaded, e->row, len));
    message(OMCI_MT_GET_NEXT, OMCI_ME_EXT_VLAN, 1);
    omci_put_be16(request + 8, OMCI_ATTR_BIT(6)); omci_put_be16(request + 10, i);
    exchange(); CHECK(response[8] == OMCI_RC_PARAM_ERROR);
    /* Delete and absent-key delete are successful and stay isolated. */
    r = row_for_vid(1); gpon_ext_vlan_row_encode(&r, raw); memset(raw + 8, 0xff, 8);
    set(1, OMCI_ATTR_BIT(6), raw, 16, OMCI_RC_OK);
    CHECK(e->nrow == GPON_EXT_VLAN_ROWS - 1);
    set(1, OMCI_ATTR_BIT(6), raw, 16, OMCI_RC_OK);
    CHECK(e->nrow == GPON_EXT_VLAN_ROWS - 1);
    r = row_for_vid(1000); write_row(1, &r, OMCI_RC_OK);
    CHECK(e->nrow == GPON_EXT_VLAN_ROWS && gpon_ext_vlan_nrow(&onu.vlan, 2) == 3);
    /* Unsupported and read-only attributes reject the complete Set. */
    old_mds = onu.mds;
    set(1, OMCI_ATTR_BIT(3) | OMCI_ATTR_BIT(9), values, 3, OMCI_RC_ATTR_FAILED);
    CHECK(be16(response + 9) == OMCI_ATTR_BIT(9) && be16(response + 11) == OMCI_ATTR_BIT(3));
    set(1, OMCI_ATTR_BIT(2), values, 2, OMCI_RC_ATTR_FAILED);
    CHECK(be16(response + 11) == OMCI_ATTR_BIT(2) && onu.mds == old_mds);
    /* A reserved treatment must not replace an existing valid key. */
    before_vlan = onu.vlan;
    r = row_for_vid(2); r.t_in_pri = 13; write_row(1, &r, OMCI_RC_ATTR_FAILED);
    CHECK(!memcmp(&before_vlan, &onu.vlan, sizeof(before_vlan)) && onu.mds == old_mds);
    /* Corruption is rejected before modifying any table or replay state. */
    request[10] ^= 1;
    CHECK(omci_onu_input_ex(&onu, request, OMCI_LEN, response, &accepted) == 0);
    CHECK(!memcmp(&before_vlan, &onu.vlan, sizeof(before_vlan)) && onu.mds == old_mds);
}

static void dscp_and_upload(void)
{
    u8 map[24], val[29];
    unsigned int i, n, rows;
    u16 masks[2] = {0, 0};
    reset();
    CHECK(omci_store_put(&onu, 0xffee, 0x6000, NULL, 0));
    create(1, 10, 0x101, OMCI_RC_OK);
    CHECK(omci_store_put(&onu, 0xffee, 0x6001, NULL, 0));
    create(2, 2, 0x102, OMCI_RC_OK);
    CHECK(omci_store_put(&onu, 0xffee, 0x6002, NULL, 0));
    for (i = 0; i < 24; i++) map[i] = (i * 53 + 17) & 0xff;
    /* Five other bytes plus DSCP fit a single atomic baseline Set. */
    val[0] = 0x88; val[1] = 0xa8; val[2] = 0x91; val[3] = 0; val[4] = 2;
    memcpy(val + 5, map, 24);
    set(1, OMCI_ATTR_BIT(3) | OMCI_ATTR_BIT(4) | OMCI_ATTR_BIT(5) | OMCI_ATTR_BIT(8),
        val, sizeof(val), OMCI_RC_OK);
    get(1, OMCI_ATTR_BIT(8)); CHECK(!memcmp(response + 11, map, 24));
    get(2, OMCI_ATTR_BIT(8)); for (i = 0; i < 24; i++) CHECK(!response[11+i]);
    CHECK(onu.vlan.attr_owed == 0);
    message(OMCI_MT_GET_NEXT, OMCI_ME_EXT_VLAN, 1);
    omci_put_be16(request + 8, OMCI_ATTR_BIT(8)); exchange();
    CHECK(response[8] == OMCI_RC_PARAM_ERROR); /* fixed bytes, not a table */
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0); exchange();
    rows = be16(response + 8); CHECK(rows == onu.nrows + 7);
    for (n = 0, i = onu.nrows; i < rows; i++) {
        message(OMCI_MT_MIB_UPLOAD_NX, OMCI_ME_ONU_DATA, 0);
        omci_put_be16(request + 8, i); exchange();
        if ((i - onu.nrows) % 3 == 0) {
            CHECK(be16(response + 8) == 0xffee);
            CHECK(be16(response + 10) == 0x6000 + (i - onu.nrows) / 3);
            CHECK(be16(response + 12) == 0);
            continue;
        }
        CHECK(be16(response + 8) == OMCI_ME_EXT_VLAN);
        CHECK(be16(response + 10) == 1 + n / 2);
        CHECK(!(be16(response + 12) & OMCI_ATTR_BIT(6)));
        CHECK(!(masks[n/2] & be16(response + 12)));
        masks[n/2] |= be16(response + 12);
        if (n % 2) {
            CHECK(be16(response + 12) == OMCI_ATTR_BIT(8));
            if (n == 1) CHECK(!memcmp(response + 14, map, 24));
            else for (unsigned int j=0; j<24; j++) CHECK(!response[14+j]);
        } else CHECK(be16(response + 12) == 0xfa00);
        n++;
    }
    CHECK(n == 4 && masks[0] == 0xfb00 && masks[1] == 0xfb00);
    message(OMCI_MT_MIB_RESET, OMCI_ME_ONU_DATA, 0); exchange();
    CHECK(response[8] == OMCI_RC_OK && accepted.kind == OMCI_ACCEPT_RESET);
    CHECK(onu.mds == 0 && onu.store_n == 0);
    CHECK(!gpon_ext_vlan_find(&onu.vlan, 1) && !gpon_ext_vlan_find(&onu.vlan, 2));
    create(1, 2, 0x101, OMCI_RC_OK);
    get(1, OMCI_ATTR_BIT(8)); for (i = 0; i < 24; i++) CHECK(!response[11+i]);
    for (i = 0; i < 3; i++) CHECK(!memcmp(gpon_ext_vlan_raw(&onu.vlan, 1, i), defaults[i], 16));
}

/* Run through normal request parsing, CRC and replay for both priorities.
 * The linker wraps only this executable's allocator to exercise exhaustion. */
static int allocations_before_failure = -1;
void *__real_malloc(size_t size);

void *__wrap_malloc(size_t size)
{
    if (allocations_before_failure == 0)
        return NULL;
    if (allocations_before_failure > 0)
        allocations_before_failure--;
    return __real_malloc(size);
}

static void read_upload_row(u16 seq)
{
    message(OMCI_MT_MIB_UPLOAD_NX, OMCI_ME_ONU_DATA, 0);
    omci_put_be16(request + 8, seq);
    exchange();
}

static void upload_snapshot(void)
{
    const u8 old_tpid[] = {0x81, 0x00}, new_tpid[] = {0x88, 0xa8};
    u8 original[32], upload_request[OMCI_LEN], saved_reply[OMCI_LEN];
    u16 row, total;
    reset();
    create(0x1234, 2, 0x101, OMCI_RC_OK);
    set(0x1234, OMCI_ATTR_BIT(3), old_tpid, 2, OMCI_RC_OK);
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
    exchange();
    total = be16(response + 8);
    row = onu.nrows;
    CHECK(total == row + 2);
    memcpy(upload_request, request, OMCI_LEN);
    memcpy(saved_reply, response, OMCI_LEN);

    /* A Set in the other priority channel cannot change the snapshot or
     * cause a repeated Upload to capture a second time. */
    tid |= 0x8000;
    set(0x1234, OMCI_ATTR_BIT(3), new_tpid, 2, OMCI_RC_OK);
    tid &= 0x7fff;
    memcpy(request, upload_request, OMCI_LEN);
    exchange();
    CHECK(!memcmp(saved_reply, response, OMCI_LEN));
    read_upload_row(row);
    CHECK(be16(response + 8) == 171 && be16(response + 10) == 0x1234);
    CHECK(be16(response + 12) == 0xfa00 && be16(response + 17) == 0x8100);
    memcpy(original, response + 8, sizeof(original));
    read_upload_row(total);
    for (unsigned int j = 8; j < 40; j++) CHECK(response[j] == 0);
    read_upload_row(row);
    CHECK(!memcmp(original, response + 8, sizeof(original)));
    u32 epoch = onu.mib_epoch, generation = onu.mib_value_gen;
    allocations_before_failure = 2;
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
    omci_finalize(request);
    CHECK(!omci_onu_input_ex(&onu, request, OMCI_LEN, response, &accepted));
    CHECK(onu.mib_epoch == epoch && onu.mib_value_gen == generation);
    read_upload_row(row);
    CHECK(!memcmp(original, response + 8, sizeof(original)));
    allocations_before_failure = -1;
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
    exchange();
    read_upload_row(row);
    CHECK(be16(response + 17) == 0x88a8);
    message(OMCI_MT_DELETE, OMCI_ME_EXT_VLAN, 0x1234);
    exchange();
    read_upload_row(row);
    CHECK(be16(response + 8) == 171);
    message(OMCI_MT_MIB_RESET, OMCI_ME_ONU_DATA, 0);
    exchange();
    read_upload_row(row);
    for (unsigned int j = 8; j < 40; j++) CHECK(response[j] == 0);

    /* Fail both the root allocation and an intermediate block, then
     * resend the exact TCI and bytes. No partial row or count may escape. */
    CHECK(onu.nrows > OMCI_UPLOAD_BLOCK_ROWS * 2);
    allocations_before_failure = 0;
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
    omci_finalize(request);
    CHECK(!omci_onu_input_ex(&onu, request, OMCI_LEN, response, &accepted));
    CHECK(!onu.mib_upload_started && !onu.upload);
    CHECK(!omci_mib_upload_read(&onu, 0, original));
    allocations_before_failure = 2;
    CHECK(!omci_onu_input_ex(&onu, request, OMCI_LEN, response, &accepted));
    CHECK(!onu.mib_upload_started && !onu.upload);
    allocations_before_failure = -1;
    exchange();
    total = be16(response + 8);
    CHECK(total == onu.nrows + onu.store_n && onu.upload->blocks[1]);
    read_upload_row(total - 1);
    CHECK(be16(response + 8) != 0);
    omci_onu_reinit(&onu, (const u8 *)"TEST0000", 0);
    CHECK(!onu.mib_upload_started && !onu.upload);
}

static void number(unsigned int n)
{
    char s[16]; unsigned int i = sizeof(s) - 1;
    s[i] = 0;
    do { s[--i] = '0' + n % 10; n /= 10; } while (n);
    puts(s + i);
}

int main(void)
{
    upload_snapshot();
    model_semantics();
    defaults_create_and_capacity();
    table_transactions();
    dscp_and_upload();
    puts("Production OMCI ME 171: PASS; assertions / message exchanges / ONU bytes:");
    number(checks); number(exchanges); number(sizeof(onu));
    return 0;
}
