/* SPDX-License-Identifier: GPL-2.0-only */
/* Use the production parser and graph through the existing OMCI test harness. */
#define main omci_full_suite_main
#include "omci_service_test.c"
#undef main

struct access_port {
    u16 vid;
    u16 gem;
    u16 tcont;
    u16 alloc;
};

/* Each row represents one class 84 / class 47 instance in ascending order. */
static const struct access_port ports[] = {
    { 100,  261, 0x8000, 0x0105 },
    { 200,  389, 0x8001, 0x0205 },
    {  69, 3983, 0x8001, 0x0205 },
    { 300,  517, 0x8002, 0x0305 },
    { 400,  645, 0x8003, 0x0405 },
};

static void early_bridge(void)
{
    unsigned int i;
    const u16 pptp = 0x101;
    const u8 type = 3, capability = 1;

    omci_onu_init(&onu, (const u8 *)"TEST0000", 0);
    CHECK(omci_onu_declare_unis(&onu, &pptp, &type, 1, &pptp, &capability, 1));
    CHECK(omci_inst_exists(&onu, 11, pptp));
    CHECK(omci_inst_exists(&onu, 329, OMCI_VEIP_INST));
    bridge(0);
    ctp(1, 4095, 0, 2);
    iw(281, 1, 1, 1, 0);
    for (i = 0; i < sizeof(ports) / sizeof(ports[0]); i++) {
        const struct access_port *access = &ports[i];
        u16 inst = i + 1;
        u8 allocation[2];

        omci_put_be16(allocation, access->alloc);
        set(262, access->tcont, OMCI_ATTR_BIT(1), allocation, 2, OMCI_RC_OK);
        ctp(inst + 1, access->gem, access->tcont, 3);
        iw(266, inst, inst + 1, 1, 0);
        port(inst, 0, 5, inst);
        filter(inst, access->vid, 0x04);
    }
}

static void check_routes(unsigned int count, unsigned int missing)
{
    CHECK(walk(64) == 0);
    CHECK(stats.interworking_points == 6);
    CHECK(stats.routes == count && route_count == count);
    CHECK(stats.unresolved == missing);
    CHECK(!stats.conflicts && !stats.unsupported && !stats.locked);
    for (unsigned int i = 0; i < route_count; i++) {
        const struct omci_service_route *path = &routes[i];

        CHECK(path->bridge == 0);
        if (path->iw_class == 281) {
            CHECK(path->direction == 2 && path->gem_port == 4095);
            continue;
        }
        CHECK(path->iw_class == 266 && path->iw_inst >= 1 && path->iw_inst <= 5);
        const struct access_port *access = &ports[path->iw_inst - 1];

        CHECK(path->ani_bridge_port == path->iw_inst);
        CHECK(path->gem_port == access->gem && path->tcont_inst == access->tcont);
        CHECK(path->direction == 3 && (path->flags & OMCI_SERVICE_ALLOC_KNOWN));
        CHECK(path->alloc_id == access->alloc);
    }
}

int main(void)
{
    early_bridge();
    check_routes(0, 6);

    /* Synthetic controls. Every added edge is withdrawn before the next case. */
    bridge(7);
    port(11, 7, 1, 0x101);
    check_routes(0, 6);
    del(47, 11);
    port(11, 0, 1, 0x101);
    check_routes(5, 1);
    port(12, 0, 6, 1);
    check_routes(6, 0);
    del(47, 12);
    del(47, 11);
    port(13, 0, 11, OMCI_VEIP_INST);
    check_routes(5, 1);
    del(47, 13);
    check_routes(0, 6);
    puts("Early access-side bridge topology and one-edge controls passed.");
    return 0;
}
