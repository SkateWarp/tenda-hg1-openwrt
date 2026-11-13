/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual driver functions run against a synthetic CAM and register boundary.
 * This tests resource lifetime and recovery, not Realtek MMIO or GPON timing. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define BIT(n) (1u << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define READ_ONCE(a) (a)
#define WRITE_ONCE(a,b) ((a)=(b))
#define __ffs(a) __builtin_ctz(a)
#define luna_log(...) ((void)0)
#define pr_err(...) ((void)0)
#define pr_warn(...) ((void)0)
#define pr_warn_ratelimited(...) ((void)0)
#define GPON_DATA_TCONT 8
#define GPON_OMCC_TCONT 16
#define GPON_OMCC_TCONT_ALT 1
#define GPON_OMCC_PHYS_QID (swc->omcc_phys_qid)
#define GPON_OMCC_FLOW 0
#define GPON_DATA_FLOW 1
#define GPON_CTRL_FLOW 3
#define LUNA_IDLE_TCONT_FIRST 9
#define LUNA_IDLE_TCONT_N 7
#define LUNA_SVC_FLOW_FIRST 4
#define LUNA_SVC_VIDS 12
#define GPON_GTC_CAM_OP_CLEAN 0
#define GPON_UNSUP_RANGE 0
#define LUNA_CAM_ALLOC 0
#define LUNA_CAM_PORT 1
enum { PI_PON_SIDVALID, PI_PON_SCH_QMAP, PI_PON_TCONT_EN,
       PI_PON_SID2QID, PI_PON_SID_Q_MAP_DS, PI_PON_WFQ_TYPE,
       PI_PON_WFQ_WEIGHT, PACKED_COUNT };
#define PI_PON_QID_PIR_RATE 0x1000
#define PI_PON_QID_CIR_RATE 0x1200
#define PI_QID_RATE_STRIDE 4
#define GPON_GTC_DS_TRAFFIC_CFG 0x100
#define DS_TRAFFIC_CFG_STRIDE 4
static struct {
    unsigned omcc_phys_qid, scratch_phys_qid, classify_sid_num;
    unsigned tcont_queue_max, tcont_group, sch_qmap_bits;
} chip, *swc = &chip;
static struct { struct { unsigned gem_us_port_map, gem_us_port_stride; } gtc; } luna_gpon_chip;
static int gpon_io;
static u16 luna_idle_alloc[LUNA_IDLE_TCONT_N], luna_svc_gem[LUNA_IDLE_TCONT_N];
static bool luna_idle_owned[LUNA_IDLE_TCONT_N], luna_idle_ready[LUNA_IDLE_TCONT_N];
static bool luna_svc_ready[LUNA_IDLE_TCONT_N];
static u32 luna_svc_vid_flow[LUNA_SVC_VIDS];
static u16 luna_data_tcont_alloc, gpon_omcc_alloc;
static u8 luna_data_qid;
static bool relatch_us, ctrl_queue, sidvalid_last, luna_data_admitted;
static bool gpon_data_installed, gpon_data_tcont_installed;
static struct {
    struct { u16 alloc, gem; bool installed, rides_omcc; } armed;
    bool alloc_dirty, queue_dirty, gem_dirty, sid_dirty, stamp_dirty;
} luna_data;
static struct {
    u16 onu_id;
    u32 data_alloc_assigned[128];
    bool data_tcont_installed;
} luna_ploam;
struct omci_vlan_service { u16 alloc_id, gem_port, vid; bool alloc_known; };
static struct { int (*tx_idle)(void *, u8); void *cookie; } luna_omci;
static u32 packed[PACKED_COUNT][128], rates[256], gtc_regs[256];
static u32 alloc_cam[32], gem_cam[32];
static unsigned steps, fail_at, fail_mode, cases, fences, writes;
static unsigned main_alloc_writes;
static int pending_flow;
static u32 queried_flows;
/* Mode 1: refuse before effect; 2: uncertain completion after effect;
 * mode 3: acknowledge a dropped write, caught by the production readback. */
static bool fail(void) { return ++steps == fail_at; }
static int tx_idle(void *cookie, u8 flow)
{
    (void)cookie;
    assert(flow < 32);
    fences++; queried_flows |= BIT(flow);
    return pending_flow == flow ? -EAGAIN : 0;
}
static unsigned reg_at(unsigned reg) { return reg; }
static u16 gpon_gem_us_port_id(u16 gem) { return gem & 0xfff; }
static bool gpon_data_alloc_valid(u16 a) { return a <= 4095 && a != 254 && a != 255; }
static bool gpon_ploam_data_alloc_known(const void *ploam, u16 a)
{ return a <= 4095 && !!(luna_ploam.data_alloc_assigned[a / 32] & BIT(a % 32)); }
static void gpon_ploam_set_data_installed(void *ploam, bool b) { (void)b; }
static void gpon_unsup_report(const char *a, int b, unsigned c, const char *d, const void *e, size_t f) {}
static u32 pi_packed_get(unsigned base, unsigned i, unsigned width)
{
    assert(base < PACKED_COUNT && i < 128);
    return packed[base][i];
}
static void pi_packed_set(unsigned base, unsigned i, unsigned width, u32 v)
{
    bool hit = fail();
    assert(base < PACKED_COUNT && i < 128);
    if (!hit || fail_mode == 2) packed[base][i] = v;
    writes++;
}
static u32 pi_rd(unsigned reg)
{ assert(reg >= 0x1000 && reg < 0x1400); return rates[(reg - 0x1000) / 4]; }
static void pi_field(unsigned reg, unsigned hi, unsigned lo, u32 value)
{
    bool hit = fail();
    assert(reg >= 0x1000 && reg < 0x1400);
    if (!hit || fail_mode == 2) rates[(reg - 0x1000) / 4] = value;
    writes++;
}
static u32 gpon_rd(unsigned reg)
{ assert(reg / 4 < ARRAY_SIZE(gtc_regs)); return gtc_regs[reg / 4]; }
static void gpon_wr(unsigned reg, u32 value)
{
    bool hit = fail();
    assert(reg / 4 < ARRAY_SIZE(gtc_regs));
    if (!hit || fail_mode == 2) gtc_regs[reg / 4] = value;
    writes++;
}
static void gpon_field(unsigned reg, unsigned hi, unsigned lo, u32 value)
{ gpon_wr(reg, value); }
static int luna_alloc_cam_write(u8 t, u16 alloc)
{
    bool hit = fail();
    assert(t < 32);
    /* Ownership must already exist when a submitted write can take effect. */
    if (t == GPON_DATA_TCONT) { assert(luna_data.alloc_dirty); main_alloc_writes++; }
    if (t >= 9 && t <= 15) assert(luna_idle_owned[t - 9]);
    if (!hit || fail_mode == 2) alloc_cam[t] = BIT(16) | alloc;
    writes++;
    return hit && fail_mode != 3 ? -ETIMEDOUT : 0;
}
static int luna_port_cam_write(u8 flow, u16 gem)
{
    bool hit = fail();
    assert(flow < 32);
    if (flow >= 4 && flow <= 10) assert(luna_svc_gem[flow - 4] == gem);
    if (!hit || fail_mode == 2) gem_cam[flow] = BIT(16) | gem;
    writes++;
    return hit && fail_mode != 3 ? -ETIMEDOUT : 0;
}
static int gpon_alloc_cam_read(u8 t) { return fail() ? -EIO : (int)alloc_cam[t]; }
static int gpon_ds_cam_read(u8 f) { return fail() ? -EIO : (int)gem_cam[f]; }
static int luna_cam_xact(unsigned which, unsigned op, u8 i, void *value, void *valid)
{
    bool hit = fail();
    assert(i < 32 && op == GPON_GTC_CAM_OP_CLEAN);
    if (!hit || fail_mode == 2) (which == LUNA_CAM_ALLOC ? alloc_cam : gem_cam)[i] = 0;
    writes++;
    return hit && fail_mode != 3 ? -ETIMEDOUT : 0;
}
static bool gpon_gtc_us_gem_stamp(void *io, const void *layout, u8 f, u16 gem)
{
    bool hit = fail();
    unsigned reg = luna_gpon_chip.gtc.gem_us_port_map + f * 4;
    if (!hit || fail_mode == 2) gtc_regs[reg / 4] = gem;
    writes++;
    return !hit || fail_mode == 3;
}
static int luna_queue_drain(u8 qid)
{
    assert(qid != GPON_OMCC_PHYS_QID);
    return fail() ? -ETIMEDOUT : 0;
}
static void luna_us_classify_edge(void) {}
static void luna_queue_arm(u8 qid);
static u8 luna_tcont_phys_qid(u8 t);
static u8 luna_svc_flow(unsigned i);
static u8 luna_svc_qid(unsigned i);
static int luna_data_retire(void);
#include "luna_service_pool.inc"
#include "driver_functions.inc"

static void reset(unsigned family)
{
    memset(packed, 0, sizeof(packed)); memset(rates, 0, sizeof(rates));
    memset(gtc_regs, 0, sizeof(gtc_regs)); memset(alloc_cam, 0, sizeof(alloc_cam));
    memset(gem_cam, 0, sizeof(gem_cam)); memset(&luna_data, 0, sizeof(luna_data));
    memset(&luna_ploam, 0, sizeof(luna_ploam));
    memset(luna_idle_alloc, 0, sizeof(luna_idle_alloc));
    memset(luna_idle_owned, 0, sizeof(luna_idle_owned));
    memset(luna_idle_ready, 0, sizeof(luna_idle_ready));
    memset(luna_svc_gem, 0, sizeof(luna_svc_gem));
    memset(luna_svc_ready, 0, sizeof(luna_svc_ready));
    memset(luna_svc_vid_flow, 0, sizeof(luna_svc_vid_flow));
    chip.omcc_phys_qid = family == 1 ? 127 : family == 2 ? 120 : 64;
    chip.tcont_queue_max = family == 1 ? 8 : 32;
    chip.tcont_group = family == 1 ? 1 : 8;
    chip.sch_qmap_bits = family == 1 ? 8 : 32;
    chip.classify_sid_num = 32; chip.scratch_phys_qid = 126;
    luna_gpon_chip.gtc.gem_us_port_map = 0x200;
    luna_gpon_chip.gtc.gem_us_port_stride = 4;
    luna_ploam.onu_id = 7; gpon_omcc_alloc = 0;
    luna_data_tcont_alloc = 0; luna_data_qid = luna_tcont_phys_qid(GPON_DATA_TCONT);
    luna_data_admitted = gpon_data_installed = gpon_data_tcont_installed = false;
    steps = fail_at = fail_mode = fences = writes = main_alloc_writes = 0;
    ctrl_queue = true; relatch_us = true; sidvalid_last = false;
    luna_omci.tx_idle = tx_idle;
    pending_flow = -1; queried_flows = 0;
    /* A failed zero write must be distinguishable from reset defaults. */
    for (unsigned q = 0; q < 128; q++) {
        rates[128 + q] = 3;
        packed[PI_PON_WFQ_TYPE][q] = 1;
    }
}
static void assigned(u16 a) { luna_ploam.data_alloc_assigned[a / 32] |= BIT(a % 32); }
static struct omci_vlan_service service(u16 a, u16 g, u16 v)
{ return (struct omci_vlan_service){a, g, v, true}; }
static void assert_idle(unsigned i, u16 a)
{
    assert(luna_idle_owned[i] && luna_idle_ready[i] && luna_idle_alloc[i] == a);
    assert(alloc_cam[9 + i] == (BIT(16) | a));
    assert(packed[PI_PON_TCONT_EN][9 + i] == 1);
}
static void assert_service(unsigned i, u16 g)
{
    unsigned f = luna_svc_flow(i), q = luna_svc_qid(i);
    assert(luna_svc_gem[i] == g && luna_svc_ready[i]);
    assert(gem_cam[f] == (BIT(16) | g));
    assert(gtc_regs[(0x200 + f * 4) / 4] == g);
    assert(packed[PI_PON_SIDVALID][f] == 1 && packed[PI_PON_SID2QID][f] == q);
    assert(packed[PI_PON_SCH_QMAP][9 + i] & BIT(q % swc->tcont_queue_max));
}
static void assert_empty(unsigned i)
{
    unsigned f = luna_svc_flow(i);
    assert(!luna_idle_owned[i] && !luna_idle_ready[i] && !luna_svc_gem[i] && !luna_svc_ready[i]);
    assert(!alloc_cam[9 + i] && !gem_cam[f] && !packed[PI_PON_TCONT_EN][9 + i]);
    assert(!packed[PI_PON_SIDVALID][f] && !packed[PI_PON_SCH_QMAP][9 + i]);
    assert(!gtc_regs[(0x200 + f * 4) / 4]);
}

static void run_faults(unsigned family)
{
    unsigned limit;
    struct omci_vlan_service svc = service(0, 3000, 500);
    reset(family); assert(!luna_idle_install(0, 0)); limit = steps;
    for (unsigned mode = 1; mode <= 3; mode++) for (unsigned fault = 1; fault <= limit; fault++) {
        reset(family); fail_mode = mode; fail_at = fault;
        int rc = luna_idle_install(0, 0);
        fail_at = 0;
        if (!rc) assert_idle(0, 0);
        if (luna_idle_owned[0]) {
            assert(luna_idle_holds(0));
            assert(!luna_idle_release(0));
        }
        assert_empty(0);
        assert(!luna_idle_install(0, 0)); assert_idle(0, 0); cases++;
    }
    reset(family); assert(!luna_idle_install(0, 0)); steps = 0;
    assert(!luna_svc_install(0, 3000)); limit = steps;
    for (unsigned mode = 1; mode <= 3; mode++) for (unsigned fault = 1; fault <= limit; fault++) {
        reset(family); assert(!luna_idle_install(0, 0)); steps = 0;
        fail_mode = mode; fail_at = fault;
        int rc = luna_svc_install(0, 3000);
        fail_at = 0;
        luna_svc_publish(&svc, 1);
        if (!rc) assert_service(0, 3000);
        else assert(!luna_svc_ready[0] && !luna_svc_vid_flow[0]);
        /* Same desired GEM after a partial install must still be retried. */
        luna_services_sync(&svc, 1);
        assert_service(0, 3000); assert(luna_svc_vid_flow[0] == (500u << 8 | 4));
        assert(!luna_idle_release(0)); assert_empty(0); cases++;
    }
    reset(family); assert(!luna_idle_install(0, 0)); assert(!luna_svc_install(0, 3000));
    luna_svc_publish(&svc, 1); steps = 0; assert(!luna_idle_release(0)); limit = steps;
    for (unsigned mode = 1; mode <= 3; mode++) for (unsigned fault = 1; fault <= limit; fault++) {
        reset(family); assert(!luna_idle_install(0, 0)); assert(!luna_svc_install(0, 3000));
        luna_svc_publish(&svc, 1); steps = 0; fail_mode = mode; fail_at = fault;
        int rc = luna_idle_release(0); fail_at = 0;
        assert(!luna_svc_ready[0] && !luna_svc_vid_flow[0]);
        if (rc) assert(luna_idle_owned[0]);
        assert(!luna_idle_release(0)); assert_empty(0); cases++;
    }
}

static void main_handoff_faults(unsigned family)
{
    unsigned limit;
    reset(family); assert(!luna_idle_install(0, 0)); assert(!luna_svc_install(0, 3000));
    steps = 0; assert(!gpon_install_tcont(GPON_DATA_TCONT, 0)); limit = steps;
    for (unsigned mode = 1; mode <= 3; mode++) for (unsigned fault = 1; fault <= limit; fault++) {
        reset(family); assert(!luna_idle_install(0, 0)); assert(!luna_svc_install(0, 3000));
        steps = 0; fail_at = fault; fail_mode = mode;
        int rc = gpon_install_tcont(GPON_DATA_TCONT, 0); fail_at = 0;
        if (luna_idle_owned[0]) assert(!main_alloc_writes && !luna_data.alloc_dirty);
        if (!rc) assert(luna_data.alloc_dirty && alloc_cam[8] == BIT(16));
        assert(!luna_data_retire()); assert(!luna_idle_retire_all());
        assert(!alloc_cam[8] && !luna_data_dirty()); assert_empty(0);
        assert(!gpon_install_tcont(GPON_DATA_TCONT, 0));
        assert(luna_data.alloc_dirty && luna_data_tcont_alloc == 0);
        assert(!luna_data_retire()); cases++;
    }
    /* Exercise the production data-retirement readback and both US stamps. */
    reset(family); assert(!gpon_install_tcont(GPON_DATA_TCONT, 1024));
    luna_data.gem_dirty = luna_data.stamp_dirty = luna_data.sid_dirty = true;
    gem_cam[1] = BIT(16) | 3000;
    gtc_regs[0x204 / 4] = gtc_regs[0x20c / 4] = 3000;
    packed[PI_PON_SIDVALID][1] = packed[PI_PON_SIDVALID][3] = 1;
    steps = 0; assert(!luna_data_retire()); limit = steps;
    for (unsigned mode = 1; mode <= 3; mode++) for (unsigned fault = 1; fault <= limit; fault++) {
        reset(family); assert(!gpon_install_tcont(GPON_DATA_TCONT, 1024));
        luna_data.gem_dirty = luna_data.stamp_dirty = luna_data.sid_dirty = true;
        gem_cam[1] = BIT(16) | 3000;
        gtc_regs[0x204 / 4] = gtc_regs[0x20c / 4] = 3000;
        packed[PI_PON_SIDVALID][1] = packed[PI_PON_SIDVALID][3] = 1;
        steps = 0; fail_mode = mode; fail_at = fault;
        int rc = luna_data_retire(); fail_at = 0;
        if (rc) assert(luna_data_dirty());
        assert(!luna_data_retire()); assert(!luna_data_dirty());
        assert(!gem_cam[1] && !alloc_cam[8]);
        assert(!gtc_regs[0x204 / 4] && !gtc_regs[0x20c / 4]); cases++;
    }
}

static void ownership_cases(void)
{
    struct omci_vlan_service svc[2] = {service(1024, 3000, 500), service(1025, 3001, 400)};
    reset(0); assigned(0); assigned(1024); assigned(1025); assigned(4095);
    luna_idle_tconts_sync();
    assert(luna_idle_holds(0) && luna_idle_holds(1024) && luna_idle_holds(1025) && luna_idle_holds(4095));
    assert(!luna_idle_retire_all());
    reset(0); assert(!luna_idle_install(0, 1024)); assert(!luna_idle_install(1, 1025));
    luna_services_sync(svc, 2); assert_service(0, 3000); assert_service(1, 3001);
    svc[0].gem_port = 3001; svc[1].gem_port = 3000;
    luna_services_sync(svc, 2); luna_services_sync(svc, 2);
    assert_service(0, 3001); assert_service(1, 3000);
    /* Only the owned queue bit may be removed; a foreign member prevents
     * freeing its allocation and must survive a failed global reset. */
    packed[PI_PON_SCH_QMAP][9] |= BIT(20);
    assert(luna_idle_release(1024) == -EBUSY);
    assert(packed[PI_PON_SCH_QMAP][9] == BIT(20));
    assert(luna_idle_owned[0] && alloc_cam[9]);
    assert(gpon_alloc_cam_clear_others(16) == -EBUSY);
    assert(alloc_cam[9] && luna_idle_owned[0]);
    packed[PI_PON_SCH_QMAP][9] = 0;
    assert(!gpon_alloc_cam_clear_others(16)); assert_empty(0); assert_empty(1);
    /* GEM handoff and uncertain old ownership block duplicate CAM entries. */
    reset(0); assert(!luna_idle_install(0, 1024)); assert(!luna_idle_install(1, 1025));
    assert(!luna_svc_install(0, 3000)); assert(luna_svc_install(1, 3000) == -EBUSY);
    fail_mode = 1; fail_at = steps + 1;
    assert(luna_svc_release_gem(3000)); fail_at = 0;
    assert(luna_svc_gem[0] == 3000 && luna_svc_install(1, 3000) == -EBUSY);
    assert(!luna_svc_release_gem(3000)); assert(!luna_svc_install(1, 3000));
    luna_data.armed.gem = 3001; luna_data.gem_dirty = true;
    assert(luna_svc_install(0, 3001) == -EBUSY);
    /* Resource geometry must never alias management, data or scratch. */
    reset(0); assert(!luna_idle_install(0, 1024));
    chip.scratch_phys_qid = luna_svc_qid(0);
    assert(luna_svc_install(0, 3000) == -EBUSY);
    chip.scratch_phys_qid = 126; chip.omcc_phys_qid = luna_svc_qid(0);
    assert(luna_svc_install(0, 3000) == -EBUSY);
    chip.omcc_phys_qid = 64; luna_data_qid = luna_svc_qid(0);
    assert(luna_svc_install(0, 3000) == -EBUSY);
    reset(0); packed[PI_PON_SCH_QMAP][8] = BIT(20);
    assert(gpon_install_tcont(8, 1024) == -EBUSY);
    assert(!main_alloc_writes && packed[PI_PON_SCH_QMAP][8] == BIT(20));
    /* A falsely acknowledged global CAM clean cannot authorize activation. */
    reset(0); alloc_cam[0] = BIT(16) | 4095; fail_mode = 3; fail_at = 2;
    assert(gpon_alloc_cam_clear_others(16) == -EIO);
    assert(alloc_cam[0]); fail_at = 0;
    assert(!gpon_alloc_cam_clear_others(16)); assert(!alloc_cam[0]);
    cases += 11;
}

static void pending_dma_cases(unsigned family)
{
    struct omci_vlan_service svc = service(1024, 3000, 500);
    for (unsigned flow = GPON_DATA_FLOW; flow <= GPON_CTRL_FLOW; flow += 2) {
        reset(family); assert(!gpon_install_tcont(GPON_DATA_TCONT, 1024));
        luna_data.gem_dirty = luna_data.stamp_dirty = luna_data.sid_dirty = true;
        luna_data.armed.installed = luna_data_admitted = true;
        gem_cam[1] = BIT(16) | 3000;
        gtc_regs[0x204 / 4] = gtc_regs[0x20c / 4] = 3000;
        packed[PI_PON_SIDVALID][1] = packed[PI_PON_SIDVALID][3] = 1;
        unsigned before = writes;
        pending_flow = flow;
        for (unsigned retry = 0; retry < 4; retry++) {
            assert(luna_data_retire() == -EAGAIN);
            assert(!luna_data_admitted && !luna_data.armed.installed);
            assert(writes == before && luna_data.alloc_dirty && luna_data.gem_dirty);
            assert(luna_data.stamp_dirty && luna_data.sid_dirty && luna_data.queue_dirty);
            assert(queried_flows & BIT(flow));
        }
        pending_flow = -1;
        assert(!luna_data_retire()); assert(!luna_data_dirty());
        assert(!gem_cam[1] && !alloc_cam[8]); cases++;
    }
    reset(family); assert(!luna_idle_install(0, 1024)); assert(!luna_svc_install(0, 3000));
    luna_svc_publish(&svc, 1); pending_flow = luna_svc_flow(0);
    unsigned before = writes;
    for (unsigned retry = 0; retry < 4; retry++) {
        assert(luna_idle_release(1024) == -EAGAIN);
        assert(!luna_svc_ready[0] && !luna_svc_vid_flow[0]);
        assert(writes == before && luna_idle_owned[0] && luna_svc_gem[0] == 3000);
        assert(gem_cam[4] == (BIT(16) | 3000) && alloc_cam[9] == (BIT(16) | 1024));
        assert(gpon_install_tcont(GPON_DATA_TCONT, 1024) == -EAGAIN);
        assert(!main_alloc_writes);
    }
    pending_flow = -1; assert(!luna_idle_release(1024)); assert_empty(0); cases++;
    /* A missing NIC completion callback cannot erase an outstanding owner. */
    reset(family); assert(!luna_idle_install(0, 1024)); assert(!luna_svc_install(0, 3000));
    luna_omci.tx_idle = NULL; before = writes;
    assert(luna_idle_release(1024) == -ENODEV && writes == before);
    luna_omci.tx_idle = tx_idle; assert(!luna_idle_release(1024)); cases++;
    assert(!gpon_install_tcont(GPON_DATA_TCONT, 1024)); before = writes;
    luna_omci.tx_idle = NULL;
    assert(luna_data_retire() == -ENODEV && writes == before);
    luna_omci.tx_idle = tx_idle; assert(!luna_data_retire()); cases++;
}

int main(void)
{
    for (unsigned family = 0; family < 3; family++) {
        run_faults(family); main_handoff_faults(family); pending_dma_cases(family);
    }
    ownership_cases();
#ifndef HG1_SERVICE_MIPS
    printf("GPON service ownership: %u fault and recovery cases passed\n", cases);
#else
    puts("GPON service ownership: MIPS fault and recovery cases passed");
#endif
    return 0;
}
