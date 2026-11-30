/* SPDX-License-Identifier: GPL-2.0-only */
/* An isolated OLT peer drives the driver's receive queue and captures the
 * bytes submitted to its OMCC transmit callback. No device nodes are used. */
#include "gpon_omci_me.h"
#include "gpon_lat.h"

static int queued_input(struct omci_onu *, const u8 *, unsigned int, u8 *,
                        struct omci_accepted *);
#define SERVICE_TEST_INPUT queued_input
#define HG1_PACKET_ADAPTER_TEST
#define main unused_service_model_main
#include "omci_service_test.c"
#undef main

#define GPON_MON_OMCI 1
#define GPON_MCAST_GEM 4095
#define DEFINE_SPINLOCK(name) unsigned name
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define static_assert _Static_assert
#define pr_warn_ratelimited(...) ((void)0)
/* Diagnostic formatting is outside the protocol and send path under test. */
#undef CONFIG_GPON_OLT_DIAG
#undef CONFIG_GPON_OMCI_DIAG
#include "queue_state.inc"

static bool luna_activation_ready = true, luna_hg1 = true, luna_mcast_ds_control;
static bool luna_loss_held;
enum { GPON_O5_OPERATION = 5 };
static u8 gpon_fsm_state = GPON_O5_OPERATION;
static unsigned gpon_avc_sent, gpon_omcc_gem_port = 0x123, kicks, withdrawals;
static unsigned tx_replies, scheduled, turns, holds;
static struct { unsigned avc_sent; } luna_ploam;
static struct { u32 omci_ms; } luna_marks;
static struct omci_accepted dispatched;
static u8 wire_reply[OMCI_LEN];
static bool policy_stale;
static u64 now;
static int system_bh_highpri_wq, luna_omci_work;

#define spin_lock_irqsave(lock, f) do { (f) = 0; CHECK(!*(lock)); *(lock) = 1; } while (0)

#define spin_unlock_irqrestore(lock, f) do { CHECK((f) == 0 && *(lock) == 1); *(lock) = 0; } while (0)
static u64 ktime_get_ns(void) { return ++now; }
static void luna_mark(u32 *mark) { if (!*mark) *mark = 1; }
static void queue_work(int q, int *work) { CHECK(!luna_omci_lock && work == &luna_omci_work); scheduled++; }
static void luna_omci_turnaround(u64 start) { CHECK(start && start <= now); turns++; }
static void hg1_huawei_cancel_clock_locked(void) { CHECK(luna_omci_lock); }
static void luna_omci_capture_own(const u8 *msg, int len) { CHECK(!luna_omci_lock); }
static void luna_mon_frame(unsigned type, int up, const u8 *p, unsigned len)
{
    CHECK(type == GPON_MON_OMCI && !luna_omci_lock && len == OMCI_LEN);
}
static void luna_packet_withdraw(void) { CHECK(!luna_omci_lock); policy_stale = true; withdrawals++; }
static void luna_uni_apply_kick(void) { CHECK(!luna_omci_lock && policy_stale); kicks++; }

static int record_dispatch(struct omci_onu *o, const u8 *data, unsigned len,
                           u8 *answer, struct omci_accepted *event)
{
    int n;
    CHECK(luna_omci_lock && o == &onu);
    n = omci_onu_input_ex(o, data, len, answer, event);
    dispatched = *event;
    holds++;
    return n;
}
#define omci_onu_input_ex record_dispatch
static bool luna_lease_read(void *out) { (void)out; return false; }
static bool luna_lease_model_write(u8 type) { (void)type; return false; }
static int luna_data_offload_quiesce(bool wait) { (void)wait; return 0; }
#include "queue_functions.inc"
#undef omci_onu_input_ex

static int capture_tx(void *cookie, const u8 *data, unsigned n)
{
    CHECK(cookie == &onu && !luna_omci_lock && n == OMCI_LEN && omci_mic_ok(data, n));
    if (data[2] & 0x20) {
        CHECK(dispatched.kind == OMCI_ACCEPT_NONE || policy_stale);
        memcpy(wire_reply, data, n);
        tx_replies++;
    }
    return 0;
}

static int queued_input(struct omci_onu *o, const u8 *p, unsigned len,
                        u8 *answer, struct omci_accepted *event)
{
    unsigned replies = tx_replies, mutations = luna_omci.accepted, before = withdrawals;
    CHECK(o == &onu && !luna_omci.count && omci_mic_ok(p, len));
    policy_stale = false;
    CHECK(!luna_omci_enqueue(o, p, len) && luna_omci.count == 1);
    luna_omci_poll();
    CHECK(!luna_omci.count && replies + 1 == tx_replies && scheduled == holds && holds == turns);
    CHECK(luna_omci.accepted - mutations == (dispatched.kind != OMCI_ACCEPT_NONE));
    CHECK(withdrawals - before == luna_omci.accepted - mutations && kicks == withdrawals);
    *event = dispatched;
    memcpy(answer, wire_reply, OMCI_LEN);
    return OMCI_LEN;
}

static void read_table(const u8 *wanted, const u8 *retired)
{
    u8 table[4 * 16];
    const unsigned mask = OMCI_ATTR_BIT(6);
    unsigned found = 0;
    get(171, 1, mask);
    unsigned bytes = (unsigned)be16(response + 11) << 16 | be16(response + 13);
    CHECK(bytes == (wanted ? 64u : 48u));
    for (unsigned off = 0, seq = 0; off < bytes; off += OMCI_TBL_CHUNK, seq++) {
        message(OMCI_MT_GET_NEXT, 171, 1);
        omci_put_be16(request + 8, mask);
        omci_put_be16(request + 10, seq);
        exchange();
        CHECK(response[8] == OMCI_RC_OK && be16(response + 9) == mask);
        memcpy(table + off, response + 11, min_t(unsigned, OMCI_TBL_CHUNK, bytes - off));
    }
    for (unsigned i = 0; i < bytes; i += 16) {
        if (wanted && !memcmp(table + i, wanted, 16)) found++;
        CHECK(!retired || memcmp(table + i, retired, 16));
    }
    CHECK(found == (wanted ? 1u : 0u));
}

static unsigned upload(bool present)
{
    unsigned matches = 0, mask = 0;
    message(OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0); exchange();
    unsigned total = be16(response + 8);
    CHECK(total > 0);
    for (unsigned i = 0; i < total; i++) {
        message(OMCI_MT_MIB_UPLOAD_NX, OMCI_ME_ONU_DATA, 0);
        omci_put_be16(request + 8, i); exchange();
        if (be16(response + 8) == 171 && be16(response + 10) == 1) {
            unsigned attributes = be16(response + 12);
            CHECK(attributes && !(mask & attributes) && !(attributes & OMCI_ATTR_BIT(6)));
            mask |= attributes;
            matches++;
        }
    }
    CHECK(matches == (present ? 2u : 0u) && mask == (present ? 0xfb00u : 0u));
    return total;
}

static void missing(void)
{
    message(OMCI_MT_GET, 171, 1);
    omci_put_be16(request + 8, OMCI_ATTR_BIT(6)); exchange();
    CHECK(response[8] == OMCI_RC_UNKNOWN_INST);
}

static void tag_policy(bool veip, unsigned input, unsigned output)
{
    struct omci_policy_query q = { .endpoints = { .veip = OMCI_VEIP_INST, .veip_present = veip,
                                                  .ethernet = 0x101, .ethernet_present = !veip } };
    struct omci_policy_choice choice;
    const unsigned pcp = 3u << 13;
    struct gpon_vlan_packet frame = ethernet(pcp | input);
    policy_build();
    CHECK(omci_policy_select(&policy, &q, &frame, &choice) == OMCI_POLICY_FORWARD);
    CHECK(policy.route[choice.route].path.gem_port == 500 && choice.packet.tags == 1);
    CHECK(choice.packet.tag[0].tpid == 0x8100 && choice.packet.tag[0].tci == (pcp | output));
}

static void write_tag(struct gpon_ext_vlan_row *row, u8 *raw)
{
    gpon_ext_vlan_row_encode(row, raw);
    set(171, 1, OMCI_ATTR_BIT(6), raw, 16, OMCI_RC_OK);
}

static void back_to_back(unsigned assoc, u16 uni)
{
    u8 batch[2][OMCI_LEN];
    unsigned before = tx_replies, mutations = luna_omci.accepted;
    message(OMCI_MT_DELETE, 171, 1);
    omci_finalize(request);
    memcpy(batch[0], request, OMCI_LEN);
    message(OMCI_MT_CREATE, 171, 1);
    request[8] = assoc;
    omci_put_be16(request + 9, uni);
    omci_finalize(request);
    memcpy(batch[1], request, OMCI_LEN);

    for (unsigned i = 0; i < 2; i++)
        CHECK(!luna_omci_enqueue(&onu, batch[i], OMCI_LEN));
    for (unsigned i = 0; i < 2; i++) {
        CHECK(luna_omci.count == 2 - i);
        policy_stale = false;
        luna_omci_poll();
        CHECK(tx_replies == before + i + 1 && luna_omci.count == 1 - i);
        CHECK(!memcmp(batch[i], wire_reply, 2) && !memcmp(batch[i] + 3, wire_reply + 3, 5));
        CHECK(wire_reply[2] == ((batch[i][2] & 0x1f) | 0x20) && wire_reply[8] == OMCI_RC_OK);
        CHECK(luna_omci.accepted == mutations + i + 1 && policy_stale && kicks == withdrawals);
        CHECK((omci_store_find(&onu, 171, 1) != NULL) == (i == 1));
        exchanges++;
    }
}

static void reprovision(bool veip)
{
    struct gpon_ext_vlan_row row = { .f_out_pri = 15, .f_out_vid = 4096,
        .f_in_pri = 8, .f_in_vid = 100, .t_remove = 1, .t_out_pri = 15,
        .t_in_pri = 8, .t_in_vid = 500, .t_in_tpid = 4 };
    u8 original[16], replacement[16], recreated[16];
    unsigned base, populated;
    unsigned assoc = veip ? 10 : 2, uni = veip ? OMCI_VEIP_INST : 0x101;
    simple(veip);
    base = upload(false);
    evto(1, assoc, uni);
    read_table(NULL, NULL);
    write_tag(&row, original);
    read_table(original, NULL);
    tag_policy(veip, 100, 500);
    row.t_in_vid = 700;
    write_tag(&row, replacement);
    /* A retransmission with the same transaction ID must return the retained
     * response without publishing a second mutation or incrementing MIB sync. */
    u8 retained[OMCI_LEN], previous_mds = onu.mds;
    memcpy(retained, response, OMCI_LEN);
    exchange();
    CHECK(accepted.kind == OMCI_ACCEPT_NONE && previous_mds == onu.mds);
    CHECK(!memcmp(retained, response, OMCI_LEN));
    read_table(replacement, original);
    tag_policy(veip, 100, 700);
    populated = upload(true);
    CHECK(populated == base + 2);

    del(171, 1);
    missing();
    CHECK(upload(false) == base);
    tag_policy(veip, 100, 100);
    evto(1, assoc, uni);
    read_table(NULL, replacement);
    row.f_in_vid = 200; row.t_in_vid = 900;
    write_tag(&row, recreated);
    read_table(recreated, replacement);
    tag_policy(veip, 100, 100);
    tag_policy(veip, 200, 900);
    CHECK(upload(true) == populated);
    back_to_back(assoc, uni);
    read_table(NULL, recreated);
    tag_policy(veip, 200, 200);

    message(OMCI_MT_MIB_RESET, OMCI_ME_ONU_DATA, 0); exchange();
    CHECK(response[8] == OMCI_RC_OK && accepted.kind == OMCI_ACCEPT_RESET && onu.mds == 0);
    missing();
    CHECK(upload(false) < base);
    policy_build();
    CHECK(!policy.routes && !policy.programs && !onu.store_n);
}

int main(void)
{
    CHECK(!luna_mib_profile && !luna_mib_incarnation);
    luna_omci.onu = &onu;
    luna_omci.cookie = &onu;
    luna_omci.tx = capture_tx;
    /* A completed reply presented after the IRQ inhibit cannot reach OMCC. */
    luna_loss_held = true;
    CHECK(luna_omci_send(response, OMCI_LEN) == -ESHUTDOWN);
    CHECK(!luna_omci.tx_sent && !tx_replies);
    luna_loss_held = false;
    reprovision(true);
    reprovision(false);
    CHECK(luna_omci.resets == 2 && !luna_omci.tx_errors && !luna_omci.overflow);
    CHECK(tx_replies == exchanges && luna_omci.queued == exchanges);
    puts("Queued OMCI reprovision: PASS; exchanges / mutations / resets:");
    number(exchanges); number(luna_omci.accepted); number(luna_omci.resets);
    return 0;
}
