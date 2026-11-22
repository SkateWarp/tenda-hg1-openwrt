/* SPDX-License-Identifier: GPL-2.0-only */
/* Reuse the original RX loop, policy engine, DMA adapters and packet sink. */
#define main original_ingress_tests
#include "candidate_rx_ingress.c"
#undef main

enum policy_change { KEEP_RULE, WITHDRAW_ONLY, RETAG, MOVE_ENDPOINT };

static void set_receiver_vid(u16 vid)
{
    struct gpon_vlan_program *program = &packet_candidate.program[0];
    struct gpon_ext_vlan_row rule;

    gpon_ext_vlan_row_decode(program->row[0], &rule);
    rule.f_in_vid = vid;
    gpon_ext_vlan_row_encode(&rule, program->row[0]);
}

static void queued_frame(unsigned uni, bool napi, enum policy_change change)
{
    const u16 gem = 700;
    const u8 flow = 42;
    const struct omci_runtime_owner owner = { gem, 1000, flow, 3 };
    struct omci_service_endpoints endpoints;
    struct omci_packet_decision old_decision;
    u8 frame[64], expected[64];

    reset();
    hg1_vlan_passthrough = false;
    packet_policy_init(uni, gem, flow, false);
    luna_rx_binding_set(flow, gem, true);
    packet_policy_frame(frame, true, 500);
    packet(frame, sizeof(frame), 0, 2, 0, flow);
    CHECK(!(descriptors[dataq.head].opts1 & D_OWN));
    CHECK(omci_runtime_prepare(&packet_runtime, frame, sizeof(frame), true,
                               gem, &old_decision) == OMCI_POLICY_FORWARD);
    CHECK(omci_runtime_validate(&packet_runtime, &old_decision));
    endpoints = packet_runtime.endpoints;

    if (change != KEEP_RULE) {
        omci_runtime_withdraw(&packet_runtime);
        CHECK(!omci_runtime_validate(&packet_runtime, &old_decision));
    }
    if (change == RETAG || change == MOVE_ENDPOINT) {
        set_receiver_vid(101);
        if (change == MOVE_ENDPOINT) {
            struct omci_service_route *route = &packet_candidate.route[0].path;
            route->uni_class = uni == 11 ? 329 : 11;
            route->uni_inst = 0x102;
            endpoints = (struct omci_service_endpoints) {
                .ethernet = 0x102, .veip = 0x102,
                .ethernet_present = route->uni_class == 11,
                .veip_present = route->uni_class == 329,
            };
        }
        CHECK(!omci_runtime_publish(&packet_runtime, &packet_candidate, &owner, 1,
                                    &endpoints, false));
        CHECK(!omci_runtime_validate(&packet_runtime, &old_decision));
    }

    drain(napi);
    CHECK(!lan_frames && !omci_frames);
    if (change == WITHDRAW_ONLY) {
        CHECK(!wan_frames && !delivered_len && wan.stats.rx_dropped == 1);
    } else {
        memcpy(expected, frame, sizeof(expected));
        expected[14] = 3u << 5;
        expected[15] = change == KEEP_RULE ? 100 : 101;
        CHECK(wan_frames == 1 && !wan.stats.rx_dropped);
        CHECK(delivered_len == sizeof(expected) && !memcmp(delivered, expected, sizeof(expected)));
    }
}

/* The DMA adapter controls the visibility of OWN. This comparison says
 * what the software does for each ordering, not which the ASIC produces. */
static void reused_sid(bool napi, bool completes_after_scan)
{
    const u8 flow = 42;
    const struct omci_runtime_owner next_owner = { 701, 1000, flow, 3 };
    struct omci_service_endpoints endpoints;
    u8 frame[64], expected[64];

    reset();
    hg1_vlan_passthrough = false;
    packet_policy_init(329, 700, flow, false);
    luna_rx_binding_set(flow, 700, true);
    packet_policy_frame(frame, true, 500);
    packet(frame, sizeof(frame), 0, 2, 0, flow);
    if (completes_after_scan)
        descriptors[dataq.head].opts1 |= D_OWN;
    endpoints = packet_runtime.endpoints;
    omci_runtime_withdraw(&packet_runtime);
    luna_rx_binding_set(flow, 0, false);
    rtl9602c_eth_rx_retire_completed(&ep, flow);
    CHECK(dataq.retired[dataq.head] == !completes_after_scan);

    packet_candidate.route[0].path.gem_port = next_owner.gem;
    set_receiver_vid(101);
    luna_rx_binding_set(flow, next_owner.gem, true);
    CHECK(!omci_runtime_publish(&packet_runtime, &packet_candidate, &next_owner,
                                1, &endpoints, false));
    descriptors[dataq.head].opts1 &= ~D_OWN;
    drain(napi);
    CHECK(!lan_frames && !omci_frames);
    if (completes_after_scan) {
        memcpy(expected, frame, sizeof(expected));
        expected[14] = 3u << 5;
        expected[15] = 101;
        CHECK(wan_frames == 1 && delivered_len == sizeof(expected));
        CHECK(!memcmp(delivered, expected, sizeof(expected)));
    } else {
        CHECK(!wan_frames && !delivered_len && ep.dbg_rx_retired == 1);
    }
}

int main(void)
{
    const unsigned unis[] = { 11, 329 };
    for (unsigned int i = 0; i < 2; i++)
        for (unsigned int napi = 0; napi < 2; napi++)
            for (enum policy_change change = KEEP_RULE; change <= MOVE_ENDPOINT; change++)
                queued_frame(unis[i], napi, change);
    for (unsigned int napi = 0; napi < 2; napi++)
        for (unsigned int late = 0; late < 2; late++)
            reused_sid(napi, late);
    puts("Completed RX descriptor: 16 policy changes and 4 SID reuse orderings passed");
    return 0;
}
