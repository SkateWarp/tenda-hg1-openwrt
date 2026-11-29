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

/* Both inputs carry the same Ethernet/VLAN/PPPoE/IPv4/UDP bytes. The only
 * input difference visible to the RX loop is the descriptor's CAM slot. */
static void distinct_downstream_keys(unsigned uni, bool napi, bool translate)
{
    const struct omci_runtime_owner owners[] = {{261,1000,77,3}, {389,1001,5,3}};
    const u8 pppoe[] = {
        0x88,0x64, 0x11,0,0x12,0x34,0,30, 0,0x21,
        0x45,0,0,28,0,0,0,0,64,17,0x8e,0x9a,192,0,2,1,198,51,100,2,
        0x03,0xe8,0x07,0xd0,0,8,0,0,
    };
    struct omci_service_endpoints endpoints;
    struct luna_rx_cam_view view;
    struct omci_policy_route *pass;
    u8 frame[64], expected[64];

    reset();
    hg1_vlan_passthrough = false;
    packet_policy_init(uni, owners[0].gem, owners[0].flow, false);
    endpoints = packet_runtime.endpoints;
    pass = &packet_candidate.route[1];
    *pass = packet_candidate.route[0];
    pass->path.gem_port = owners[1].gem;
    pass->path.alloc_id = owners[1].alloc;
    memset(pass->program, OMCI_POLICY_ABSENT, sizeof(pass->program));
    packet_candidate.routes = 2;
    CHECK(!omci_runtime_publish(&packet_runtime, &packet_candidate, owners, 2,
                                &endpoints, false));
    luna_rx_binding_set(77, 261, true);
    luna_rx_binding_set(5, 389, true);
    luna_rx_cam_snapshot(&view);
    CHECK(view.ready && view.gem[77] == 261 && view.gem[5] == 389);
    packet_policy_frame(frame, true, 500);
    memcpy(frame + 16, pppoe, sizeof(pppoe));
    memcpy(expected, frame, sizeof(frame));
    if (translate) {
        expected[14] = 3u << 5;
        expected[15] = 100;
    }
    packet(frame, sizeof(frame), 0, 2, 0, translate ? 77 : 5);
    drain(napi);
    CHECK(wan_frames == 1 && !lan_frames && !omci_frames && !wan.stats.rx_dropped);
    CHECK(delivered_len == sizeof(expected) && !memcmp(delivered, expected, sizeof(expected)));
}

static void downstream_cam_lifecycle(void)
{
    struct luna_rx_cam_view view;
    u64 initial;

    reset();
    rx_binding_reset();
    luna_rx_binding_set(77, 261, true);
    luna_rx_binding_set(5, 389, true);
    luna_rx_cam_snapshot(&view);
    initial = view.epoch;
    CHECK(view.ready && view.gem[77] == 261 && view.gem[5] == 389);
    luna_rx_binding_set(31, 261, true);
    luna_rx_cam_snapshot(&view);
    CHECK(view.epoch > initial && view.gem[31] == 261 && view.gem[77] == 261);
    luna_rx_binding_set(77, 0, false);
    luna_rx_binding_set(5, 4096, true);
    luna_rx_cam_snapshot(&view);
    CHECK(view.gem[77] == 0xffff && view.gem[5] == 0xffff && view.gem[31] == 261);
    data_admitted = false;
    luna_rx_cam_snapshot(&view);
    CHECK(!view.ready);
    for (unsigned int i = 0; i < LUNA_RX_BINDING_FLOWS; i++)
        CHECK(view.gem[i] == 0xffff);
    receive_only_admitted = true;
    luna_rx_cam_snapshot(&view);
    CHECK(view.ready && view.gem[31] == 261);
    luna_rx_epoch = ~(u64)0;
    luna_rx_cam_snapshot(&view);
    CHECK(!view.ready && view.gem[31] == 0xffff);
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
    for (unsigned int i = 0; i < 2; i++)
        for (unsigned int napi = 0; napi < 2; napi++)
            for (unsigned int translate = 0; translate < 2; translate++)
                distinct_downstream_keys(unis[i], napi, translate);
    downstream_cam_lifecycle();
    puts("Eight identical PPPoE inputs selected distinct GEM policies");
    puts("Completed RX descriptor: 16 policy changes and 4 SID reuse orderings passed");
    return 0;
}
