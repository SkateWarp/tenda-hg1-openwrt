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
typedef uint64_t u64;
#define BIT(n) (1u << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define READ_ONCE(a) (a)
static void check_lookup_after_store(void);
#define WRITE_ONCE(a,b) ((a)=(b), check_lookup_after_store())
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
#define LUNA_IDLE_TCONT_FIRST 8
#define LUNA_IDLE_TCONT_N 8
#define LUNA_SVC_N 60
#define LUNA_SVC_FLOW_FIRST 4
#define LUNA_SVC_VIDS 64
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
#define GPON_GTC_DS_TRAFFIC_CFG 0x400
#define DS_TRAFFIC_CFG_STRIDE 4
#define DS_TRAFFIC_IS_OMCI BIT(2)
static struct {
    unsigned omcc_phys_qid, scratch_phys_qid, classify_sid_num;
    unsigned tcont_queue_max, tcont_group, sch_qmap_bits;
} chip, *swc = &chip;
static struct { struct { unsigned gem_us_port_map, gem_us_port_stride; } gtc; } luna_gpon_chip;
static int gpon_io;
static u16 luna_idle_alloc[LUNA_IDLE_TCONT_N], luna_svc_gem[LUNA_SVC_N];
static u8 luna_svc_tcont[LUNA_SVC_N], luna_svc_queue[LUNA_SVC_N];
static bool luna_svc_owned[LUNA_SVC_N];
static bool luna_idle_owned[LUNA_IDLE_TCONT_N], luna_idle_ready[LUNA_IDLE_TCONT_N];
static bool luna_svc_ready[LUNA_SVC_N];
static bool luna_svc_downstream[LUNA_SVC_N];
static u16 gpon_omcc_gem_port = 7;
static u32 luna_svc_vid_flow[LUNA_SVC_VIDS];
static u16 luna_data_tcont_alloc, gpon_omcc_alloc;
static u8 luna_data_qid;
static bool relatch_us, ctrl_queue, sidvalid_last, luna_data_admitted;
static bool luna_receive_admitted;
static bool luna_loss_held;
static bool luna_activation_ready, huawei_failed;
static u32 luna_aes_faults;
static bool luna_aes_recovery_hold;
static bool hg1_huawei_failed(void) { return huawei_failed; }
static bool gpon_data_installed, gpon_data_tcont_installed;
static bool luna_packet_enabled;
bool luna_gpon_packet_wire_mode(void) { return false; }
static u64 packet_flows;
static int packet_alloc = -1;
static void luna_packet_withdraw(void) { packet_flows=0; }
static void luna_packet_withdraw_flow(u8 flow) { assert(flow<64); packet_flows &= ~(1ull<<flow); }
static bool luna_packet_requests_alloc(u16 alloc) { return luna_packet_enabled && packet_alloc == alloc; }

static struct {
    struct { u16 alloc, gem; bool installed, rides_omcc; } armed;
    bool alloc_dirty, queue_dirty, gem_dirty, sid_dirty, stamp_dirty;
    u8 tcont;
} luna_data;
static struct {
    u16 onu_id;
    u32 data_alloc_assigned[128];
    bool data_tcont_installed;
} luna_ploam;
struct omci_vlan_service { u16 alloc_id, gem_port, vid; bool alloc_known; };
struct omci_onu {
    struct { u8 tcont_n; } cap;
    u16 tcont_alloc[32];
    u32 tcont_alloc_written;
    bool alloc_by_omci;
};
static bool omci_farend_alloc_by_omci(const struct omci_onu *onu) { return onu->alloc_by_omci; }
struct luna_offload_ops { int (*quiesce)(void *, bool); void (*resume)(void *); };
static struct {
    int (*tx_idle)(void *, u8);
    void *cookie;
    const struct luna_offload_ops *offload;
    struct omci_onu *onu;
    bool offload_retry, offload_vid_hold;
} luna_omci;
static int offload_status, stage_wait_error;
static unsigned offload_queries, offload_resumes;
static int offload_quiesce(void *cookie, bool wait)
{
    (void)cookie;
    if (wait)
        return stage_wait_error;
    offload_queries++;
    return offload_status;
}
static void offload_resume(void *cookie) { (void)cookie; offload_resumes++; }
static const struct luna_offload_ops offload_ops = { offload_quiesce, offload_resume };
static int luna_data_offload_quiesce(bool wait);
bool luna_gpon_data_ready(void);
bool luna_gpon_receive_ready(void);
static u32 packed[PACKED_COUNT][128], rates[256], gtc_regs[512];
static u32 alloc_cam[32], gem_cam[128];
static u32 queued_pages[128], inflight_pages[128], drains[128];
static uint64_t page_queries;
static unsigned steps, fail_at, fail_mode, cases, fences, writes;
static unsigned main_alloc_writes, last_port_cam_step, cam_reads;
static int pending_flow;
static uint64_t queried_flows;
/* Mode 1: refuse before effect; 2: uncertain completion after effect;
 * mode 3: acknowledge a dropped write, caught by the production readback. */
static bool fail(void) { return ++steps == fail_at; }
static int tx_idle(void *cookie, u8 flow)
{
    (void)cookie;
    assert(flow < 64);
    assert(!(packet_flows & (1ull << flow)));
    fences++; queried_flows |= (1ull << flow);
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
{
    u32 mask = (~0u >> (31 - hi)) & (~0u << lo);
    gpon_wr(reg, (gpon_rd(reg) & ~mask) | ((value << lo) & mask));
}
static int luna_alloc_cam_write(u8 t, u16 alloc)
{
    bool hit = fail();
    assert(t < 32);
    /* Ownership must already exist when a submitted write can take effect. */
    if (t >= 8 && t <= 15) { assert(luna_idle_owned[t - 8] && luna_idle_alloc[t - 8] == alloc); main_alloc_writes++; }
    if (!hit || fail_mode == 2) alloc_cam[t] = BIT(16) | alloc;
    writes++;
    return hit && fail_mode != 3 ? -ETIMEDOUT : 0;
}
static int luna_port_cam_write(u8 flow, u16 gem)
{
    bool hit = fail();
    last_port_cam_step = steps;
    assert(flow < 128);
    if (flow >= 4 && flow < 64) assert(luna_svc_owned[flow - 4] && luna_svc_gem[flow - 4] == gem);
    if (!hit || fail_mode == 2) gem_cam[flow] = BIT(16) | gem;
    writes++;
    return hit && fail_mode != 3 ? -ETIMEDOUT : 0;
}
static int gpon_alloc_cam_read(u8 t) { return fail() ? -EIO : (int)alloc_cam[t]; }
static int gpon_ds_cam_read(u8 f) { cam_reads++; return fail() ? -EIO : (int)gem_cam[f]; }
static int luna_cam_xact(unsigned which, unsigned op, u8 i, void *value, void *valid)
{
    bool hit = fail();
    assert(i < (which == LUNA_CAM_ALLOC ? 32 : 128) && op == GPON_GTC_CAM_OP_CLEAN);
    if (!hit || fail_mode == 2) (which == LUNA_CAM_ALLOC ? alloc_cam : gem_cam)[i] = 0;
    writes++;
    return hit && fail_mode != 3 ? -ETIMEDOUT : 0;
}
static bool gpon_gtc_us_gem_stamp(void *io, const void *layout, u8 f, u16 gem)
{
    bool hit = fail();
    unsigned reg = luna_gpon_chip.gtc.gem_us_port_map + f * 4;
    /* A queued or in-flight frame still refers to this SID's GEM stamp. */
    assert(!queued_pages[f] && !inflight_pages[f]);
    if (!hit || fail_mode == 2) gtc_regs[reg / 4] = gem;
    writes++;
    return !hit || fail_mode == 3;
}
static int luna_queue_drain_wait(u8 qid, const char **wait)
{
    bool hit = fail();
    if (hit && wait)
        *wait = "post-submit";
    assert(qid != GPON_OMCC_PHYS_QID);
    drains[qid]++; writes++;
    if (!hit || fail_mode == 2)
        for (unsigned f = 0; f < 128; f++)
            if (packed[PI_PON_SID2QID][f] == qid)
                queued_pages[f] = 0;
    return hit && fail_mode != 3 ? -ETIMEDOUT : 0;
}

static int luna_queue_drain(u8 qid) { return luna_queue_drain_wait(qid, NULL); }
static int pi_sid_page_cnt(u32 flow, u32 *count)
{
    assert(flow < 64);
    page_queries |= 1ull << flow;
    *count = 0;
    if (fail()) return -ETIMEDOUT;
    *count = (0x1234u << 16) | (queued_pages[flow] + inflight_pages[flow]);
    return 2; /* Successful polling can return a positive iteration count. */
}
static int luna_flow_pages_idle(u8 flow);
static void luna_us_classify_edge(void) {}
static void luna_queue_arm(u8 qid);
static u8 luna_tcont_phys_qid(u8 t);
static u8 luna_svc_flow(unsigned i);
static u8 luna_svc_qid(unsigned i);
static int luna_data_retire(void);
static int gpon_ds_cam_clean(unsigned int f);
#include "rx_binding_test_boundary.h"
static DEFINE_SPINLOCK(luna_omci_lock);
/* Resource ownership is isolated here; gate refusal and real callback
 * ordering execute in the GEM-encryption and offload suites. */
static int luna_data_offload_block(void) { return 0; }
/* The ingress suite executes the real NIC callback against both RX rings. */
static void luna_nic_retire_completed(u8 flow) { assert(flow < 128); }
#include "luna_ds_crypto.inc"
#include "luna_upstream_lease.h"
static bool luna_lease_retiring;
static bool luna_lease_read(struct luna_upstream_lease *s) { (void)s; return false; }
static u64 luna_lease_revoke(void *cookie) { (void)cookie; return 0; }
static void luna_lease_ack(void *cookie, u64 version) { (void)cookie; (void)version; }
#include "luna_service_pool.inc"
#include "luna_downstream_pool.inc"
/* Sysfs staging uses the production ownership and retirement functions below.
 * Only serial validation, publication and device lifecycle edges are modeled. */
struct kernel_param { int unused; };
static bool luna_hg1 = true, luna_driver_ready = true, luna_hg1_optics_ready;
static bool luna_hg1_identity_staged, luna_stopping, gpon_sn_changed;
static u8 gpon_sn_bytes[8];
static int bosa_lock, stage_inhibit_error, stage_qos_error, stage_store_error;
static unsigned stage_begin_calls, stage_qos_calls, stage_publications;
static void mutex_lock(int *lock) { assert(!*lock); *lock = 1; }
static void mutex_unlock(int *lock) { assert(*lock); *lock = 0; }
static int gpon_sn_parse(const char *s, u8 parsed[8])
{
    memset(parsed, 0, 8);
    return strlen(s) == 12 ? 0 : -EINVAL;
}
static bool gpon_sn_is_set(const u8 parsed[8]) { (void)parsed; return true; }
static bool gpon_sn_differs(const char *s) { return strcmp(s, "TEST00000001") != 0; }
static void hg1_optics_config_changed_locked(void) { luna_hg1_identity_staged = false; }
static int luna_quiesce_begin_locked(void) { stage_begin_calls++; return stage_inhibit_error; }
static int hg1_huawei_quiesce(void) { stage_qos_calls++; return stage_qos_error; }
static int param_set_charp(const char *s, const struct kernel_param *kp) { return stage_store_error; }
static void luna_publish_ploam_sn(const u8 *bytes) { stage_publications++; }
static void luna_omci_identity_reset(const u8 *bytes) {}
static int luna_activate_locked(bool changed) { return 0; }
static void luna_resume_poll(void) {}
static bool control_flow_ready;
static bool luna_gpon_ctrl_flow_ready(void) { return control_flow_ready; }
#include "driver_functions.inc"

static void reset(unsigned family)
{
    rx_binding_reset();
    memset(packed, 0, sizeof(packed)); memset(rates, 0, sizeof(rates));
    memset(gtc_regs, 0, sizeof(gtc_regs)); memset(alloc_cam, 0, sizeof(alloc_cam));
    memset(gem_cam, 0, sizeof(gem_cam)); memset(&luna_data, 0, sizeof(luna_data));
    memset(queued_pages, 0, sizeof(queued_pages));
    memset(inflight_pages, 0, sizeof(inflight_pages));
    memset(drains, 0, sizeof(drains)); page_queries = 0;
    memset(&luna_ploam, 0, sizeof(luna_ploam));
    memset(&luna_ds_crypto, 0, sizeof(luna_ds_crypto)); luna_ds_crypto_ready = true;
    memset(luna_idle_alloc, 0, sizeof(luna_idle_alloc));
    memset(luna_idle_owned, 0, sizeof(luna_idle_owned));
    memset(luna_idle_ready, 0, sizeof(luna_idle_ready));
    memset(luna_svc_gem, 0, sizeof(luna_svc_gem));
    memset(luna_svc_ready, 0, sizeof(luna_svc_ready));
    memset(luna_svc_owned, 0, sizeof(luna_svc_owned));
    memset(luna_svc_downstream, 0, sizeof(luna_svc_downstream));
    memset(luna_svc_tcont, 0, sizeof(luna_svc_tcont));
    memset(luna_svc_queue, 0, sizeof(luna_svc_queue));
    memset(luna_svc_vid_flow, 0, sizeof(luna_svc_vid_flow));
    chip.omcc_phys_qid = family == 1 ? 127 : family == 2 ? 120 : 64;
    chip.tcont_queue_max = family == 1 ? 8 : 32;
    chip.tcont_group = family == 1 ? 1 : 8;
    chip.sch_qmap_bits = family == 1 ? 8 : 32;
    chip.classify_sid_num = 65; chip.scratch_phys_qid = 126;
    luna_gpon_chip.gtc.gem_us_port_map = 0x200;
    luna_gpon_chip.gtc.gem_us_port_stride = 4;
    luna_ploam.onu_id = 7; gpon_omcc_alloc = 0;
    luna_data_tcont_alloc = 0; luna_data_qid = luna_tcont_phys_qid(GPON_DATA_TCONT);
    luna_data_admitted = gpon_data_installed = gpon_data_tcont_installed = false;
    luna_receive_admitted=false;luna_activation_ready=true;huawei_failed=false;luna_aes_faults=0;
    luna_aes_recovery_hold=false;
    steps = fail_at = fail_mode = fences = writes = main_alloc_writes = 0;
    ctrl_queue = true; relatch_us = true; sidvalid_last = false;
    luna_omci.tx_idle = tx_idle;
    luna_omci.offload = &offload_ops;
    luna_omci.offload_retry = luna_omci.offload_vid_hold = false;
    luna_omci.onu = NULL;
    offload_status = 0; offload_queries = offload_resumes = 0;
    luna_packet_enabled = false; packet_flows = 0; packet_alloc = -1;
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
    assert(alloc_cam[8 + i] == (BIT(16) | a));
    assert(packed[PI_PON_TCONT_EN][8 + i] == 1);
}
static void assert_service(unsigned i, u16 g)
{
    unsigned f = luna_svc_flow(i), q = luna_svc_qid(i);
    assert(luna_svc_owned[i] && luna_svc_gem[i] == g && luna_svc_ready[i]);
    assert(gem_cam[f] == (BIT(16) | g));
    assert(gtc_regs[(0x200 + f * 4) / 4] == g);
    assert(packed[PI_PON_SIDVALID][f] == 1 && packed[PI_PON_SID2QID][f] == q);
    assert(packed[PI_PON_SCH_QMAP][luna_svc_tcont[i]] & BIT(q % swc->tcont_queue_max));
}
static void assert_empty(unsigned i)
{
    assert(!luna_idle_owned[i] && !luna_idle_ready[i] && !alloc_cam[8+i]);
    assert(!packed[PI_PON_TCONT_EN][8+i] && !packed[PI_PON_SCH_QMAP][8+i]);
    for(unsigned f=0;f<LUNA_SVC_N;f++) assert(!luna_svc_owned[f] || luna_svc_tcont[f]!=8+i);
}

static void primary(u16 alloc, u16 gem)
{
    assert(!gpon_install_tcont(GPON_DATA_TCONT,alloc));
    luna_data.armed.gem=gem; luna_data.armed.installed=true;
    luna_data.gem_dirty=luna_data.sid_dirty=luna_data.stamp_dirty=true;
    luna_data_admitted=true;
    assert(!luna_ds_port_install(1, gem, 2));
    gtc_regs[0x204/4]=gtc_regs[0x20c/4]=gem;
    packed[PI_PON_SIDVALID][1]=packed[PI_PON_SIDVALID][3]=1;
    packed[PI_PON_SID2QID][1]=luna_data_qid;
    packed[PI_PON_SID2QID][3]=luna_data_qid+1;
}
static void invariants(void)
{
    for(unsigned a=0;a<LUNA_IDLE_TCONT_N;a++) if(luna_idle_owned[a]) {
        for(unsigned b=a+1;b<LUNA_IDLE_TCONT_N;b++)
            assert(!luna_idle_owned[b] || luna_idle_alloc[a]!=luna_idle_alloc[b]);
        if(luna_idle_ready[a]) assert_idle(a,luna_idle_alloc[a]);
    }
    for(unsigned f=0;f<LUNA_SVC_N;f++) if(luna_svc_owned[f]) {
        int a=luna_alloc_slot(luna_svc_tcont[f]);
        assert(a>=0 && luna_idle_owned[a]);
        assert(luna_svc_geometry_ok(f));
        for(unsigned g=f+1;g<LUNA_SVC_N;g++) if(luna_svc_owned[g]) {
            assert(luna_svc_gem[f]!=luna_svc_gem[g]);
            assert(luna_svc_queue[f]!=luna_svc_queue[g]);
        }
        if(luna_data.gem_dirty) assert(luna_data.armed.gem!=luna_svc_gem[f]);
        if(luna_svc_ready[f]) assert_service(f,luna_svc_gem[f]);
    }
}
static void all_clear(void)
{
    fail_at=0; pending_flow=-1; luna_omci.tx_idle=tx_idle;
    assert(!luna_data_retire()); assert(!luna_idle_retire_all());
    for(unsigned a=0;a<LUNA_IDLE_TCONT_N;a++) assert_empty(a);
    for(unsigned f=0;f<LUNA_SVC_N;f++) assert(!luna_svc_owned[f] && !gem_cam[4+f]);
    assert(!luna_data_dirty());
}
static void allocation_faults(unsigned family)
{
    reset(family); assert(!luna_idle_install(0,0)); unsigned limit=steps;
    for(unsigned mode=1;mode<=3;mode++) for(unsigned fault=1;fault<=limit;fault++) {
        reset(family); fail_mode=mode; fail_at=fault;
        int rc=luna_idle_install(0,0); fail_at=0;
        if(!rc) assert_idle(0,0);
        assert(luna_idle_owned[0] == luna_idle_holds(0));
        if (!luna_idle_owned[0]) assert(!alloc_cam[8] && !writes);
        invariants(); all_clear(); assert(!luna_idle_install(0,0)); assert_idle(0,0); cases++;
    }
}
static void install_setup(unsigned family)
{
    reset(family); assigned(0); assert(!luna_idle_install(0,0));
    assert(!luna_svc_install(1,8,3001)); primary(0,3002);
}
/* Each row drives the normal stopped, unchanged-serial sysfs setter. Named
 * operations correspond to the synthetic CAM and register boundary above. */
static void warm_identity_stages(unsigned family)
{
    enum edge { HARDWARE, INHIBIT, OFFLOAD_WAIT, QOS, GEOMETRY, OFFLOAD,
                NO_IDLE, DATA_BUSY, CTRL_BUSY, STORE };
    static const struct {
        const char *phase;
        enum edge edge;
        unsigned step, mode;
        int error;
        u8 dirty;
    } failures[] = {
        { "optical-inhibit", INHIBIT, 0, 0, -EIO, 31 },
        { "quiesce-offload", OFFLOAD_WAIT, 0, 0, -ETIMEDOUT, 31 },
        { "quiesce-qos", QOS, 0, 0, -ETIMEDOUT, 31 },
        { "queue-geometry", GEOMETRY, 0, 0, -EINVAL, 31 },
        { "retire-offload", OFFLOAD, 0, 0, -EAGAIN, 31 },
        { "tx-idle-unavailable", NO_IDLE, 0, 0, -ENODEV, 31 },
        { "tx-idle-data", DATA_BUSY, 0, 0, -EAGAIN, 31 },
        { "tx-idle-control", CTRL_BUSY, 0, 0, -EAGAIN, 31 },
        { "sid-disable", HARDWARE, 1, 1, -EIO, 31 },
        { "queue-drain-data", HARDWARE, 3, 1, -ETIMEDOUT, 23 },
        { "queue-drain-control", HARDWARE, 4, 1, -ETIMEDOUT, 23 },
        { "sid-pages-data", HARDWARE, 5, 1, -ETIMEDOUT, 23 },
        { "sid-pages-control", HARDWARE, 6, 1, -ETIMEDOUT, 23 },
        { "queue-map", HARDWARE, 7, 1, -EIO, 23 },
        { "stamp-clear", HARDWARE, 8, 1, -ENODEV, 23 },
        { "stamp-readback", HARDWARE, 8, 3, -EIO, 23 },
        { "downstream-cam", HARDWARE, 10, 1, -ETIMEDOUT, 7 },
        { "store-serial", STORE, 0, 0, -ENOMEM, 0 },
    };

    memset(&luna_stage_first, 0, sizeof(luna_stage_first));
    assert(!luna_stage_first.phase && !luna_stage_first.recovered);
    for (unsigned i = 0; i < ARRAY_SIZE(failures); i++) {
        const char *serial = "TEST00000001";
        unsigned pubs = stage_publications;
        unsigned qos = stage_qos_calls;

        install_setup(family);
        unsigned qid = luna_data_qid;
        steps = 0;
        switch (failures[i].edge) {
        case INHIBIT:
            /* All cleanup runs even if earlier phases have already failed. */
            stage_inhibit_error = -EIO;
            stage_wait_error = stage_qos_error = -ETIMEDOUT;
            break;
        case OFFLOAD_WAIT: stage_wait_error = -ETIMEDOUT; stage_qos_error = -EIO; break;
        case QOS: stage_qos_error = -ETIMEDOUT; break;
        case GEOMETRY: luna_data_qid = chip.omcc_phys_qid; break;
        case OFFLOAD: offload_status = -EAGAIN; break;
        case NO_IDLE: luna_omci.tx_idle = NULL; break;
        case DATA_BUSY: pending_flow = GPON_DATA_FLOW; break;
        case CTRL_BUSY: pending_flow = GPON_CTRL_FLOW; break;
        case STORE: stage_store_error = -ENOMEM; break;
        case HARDWARE: fail_at = failures[i].step; fail_mode = failures[i].mode; break;
        }
        assert(onu_sn_set(serial, NULL) == failures[i].error);
        assert(!luna_hg1_identity_staged && stage_publications == pubs);
        assert(stage_qos_calls == qos + 1);
        assert(luna_stage_first.phase && !strcmp(luna_stage_first.phase, failures[i].phase));
        assert(luna_stage_first.error == failures[i].error);
        const char *first_wait = luna_stage_first.wait;
        if (!strncmp(failures[i].phase, "queue-drain-", 12))
            assert(first_wait && !strcmp(first_wait, "post-submit"));
        else
            assert(!first_wait);
        assert(luna_stage_first.dirty == failures[i].dirty && !luna_stage_first.recovered);
        assert_service(1, 3001);

        fail_at = 0;
        pending_flow = -1;
        luna_data_qid = qid;
        luna_omci.tx_idle = tx_idle;
        offload_status = stage_wait_error = stage_qos_error = stage_store_error = 0;
        stage_inhibit_error = -ENODEV;
        assert(onu_sn_set(serial, NULL) == -ENODEV);
        assert(!strcmp(luna_stage_first.phase, failures[i].phase));
        assert(luna_stage_first.error == failures[i].error && !luna_stage_first.recovered);
        assert(luna_stage_first.wait == first_wait);
        stage_inhibit_error = 0;
        assert(!onu_sn_set(serial, NULL));
        assert(luna_hg1_identity_staged && stage_publications == pubs + 1);
        assert(!luna_data_dirty() && luna_stage_first.recovered);
        assert(luna_stage_first.wait == first_wait);
        assert(!strcmp(luna_stage_first.phase, failures[i].phase));
        assert(luna_stage_first.error == failures[i].error && luna_stage_first.dirty == failures[i].dirty);
        assert_service(1, 3001);
        all_clear();
    }

    unsigned begins = stage_begin_calls, pubs = stage_publications;
    luna_hg1_optics_ready = true;
    assert(!onu_sn_set("TEST00000001", NULL));
    assert(onu_sn_set("TEST00000002", NULL) == -EBUSY);
    assert(onu_sn_set("invalid", NULL) == -EINVAL);
    luna_hg1_optics_ready = false;
    luna_stopping = true;
    assert(onu_sn_set("TEST00000001", NULL) == -ESHUTDOWN);
    luna_stopping = false;
    assert(stage_begin_calls == begins && stage_publications == pubs);
    assert(!strcmp(luna_stage_first.phase, "store-serial") && luna_stage_first.recovered);
}
/* Model a lockless reader between individual writer stores. Compare the
 * fast path with an exhaustive search, including duplicate VIDs. */
static bool check_lookup_stores;
static void check_lookup_after_store(void)
{
    if (!check_lookup_stores)
        return;
    for (int vid = 200; vid <= 264; vid++) {
        u8 flow = 0;
        for (unsigned i = 0; i < LUNA_SVC_VIDS; i++) {
            u32 entry = luna_svc_vid_flow[i];
            if (entry >> 8 == (u32)vid) {
                flow = entry & 0xff;
                break;
            }
        }
        assert(luna_gpon_svc_flow(vid) == flow);
    }
}

static void service_vid_lookup(unsigned family)
{
    struct omci_vlan_service entries[LUNA_SVC_VIDS];
    install_setup(family);
    assert(!luna_svc_install(0, 8, 0));
    assert(!luna_gpon_svc_flow(100));
    /* A VLAN 100 PPPoE IPv4 data frame, then LCP and discovery. */
    u8 frame[26] = { [12] = 0x81, [15] = 100, [16] = 0x88,
                     [17] = 0x64, [18] = 0x11, [25] = 0x21 };
    control_flow_ready = true;
    assert(luna_wan_tx_flow(frame, sizeof(frame), true) == GPON_DATA_FLOW);
    frame[24] = 0xc0;
    assert(luna_wan_tx_flow(frame, sizeof(frame), true) == GPON_CTRL_FLOW);
    assert(luna_wan_tx_flow(frame, sizeof(frame), false) == GPON_DATA_FLOW);
    frame[17] = 0x63;
    control_flow_ready = false;
    assert(luna_wan_tx_flow(frame, sizeof(frame), true) == GPON_DATA_FLOW);
    control_flow_ready = true;
    assert(luna_wan_tx_flow(frame, sizeof(frame), true) == GPON_CTRL_FLOW);
    for (unsigned i = 0; i < ARRAY_SIZE(entries); i++)
        entries[i] = service(0, i & 1 ? 3001 : 0, 200 + i);
    /* Two owners of the same VID retain the existing first-match order. */
    entries[0].vid = entries[1].vid;
    check_lookup_stores = true;
    luna_svc_publish(entries, ARRAY_SIZE(entries));
    assert(luna_gpon_svc_flow(201) == luna_svc_flow(0));
    frame[15] = 201;
    assert(luna_wan_tx_flow(frame, sizeof(frame), true) == luna_svc_flow(0));
    /* With a stacked VLAN the outer TPID and VID select the wire service. */
    frame[12] = 0x88; frame[13] = 0xa8; frame[16] = 0x81; frame[17] = 0;
    frame[19] = 100; frame[20] = 0x88; frame[21] = 0x64;
    assert(luna_wan_tx_flow(frame, sizeof(frame), true) == luna_svc_flow(0));
    assert(luna_gpon_svc_flow(263) == luna_svc_flow(1));
    assert(!luna_gpon_svc_flow(100));
    luna_svc_unpublish(0);
    assert(luna_wan_tx_flow(frame, sizeof(frame), true) == luna_svc_flow(1));
    for (unsigned i = 1; i < ARRAY_SIZE(entries); i++)
        assert(luna_gpon_svc_flow(200 + i) == (i & 1 ? luna_svc_flow(1) : 0));
    assert(!luna_gpon_svc_flow(0) && !luna_gpon_svc_flow(-1));
    /* Republish a smaller inventory with the surviving owner, then clear it. */
    luna_svc_publish(entries, 4);
    assert(luna_gpon_svc_flow(201) == luna_svc_flow(1));
    assert(luna_gpon_svc_flow(203) == luna_svc_flow(1));
    assert(!luna_gpon_svc_flow(263));
    luna_svc_publish(entries, 0);
    assert(!luna_gpon_svc_flow(201) && !luna_gpon_svc_flow(203));
    check_lookup_stores = false;
    all_clear();
    cases++;
}

static void gem_install_faults(unsigned family)
{
    struct omci_vlan_service svc[2]={service(0,0,500),service(0,3001,400)};
    install_setup(family); steps=0; assert(!luna_svc_install(0,8,0)); unsigned limit=steps;
    for(unsigned mode=1;mode<=3;mode++) for(unsigned fault=1;fault<=limit;fault++) {
        install_setup(family); unsigned alloc_writes=main_alloc_writes;
        u8 sibling_queue=luna_svc_queue[1], main_queue=luna_data_qid;
        steps=0; fail_mode=mode; fail_at=fault;
        int rc=luna_svc_install(0,8,0); fail_at=0;
        luna_svc_publish(svc,2);
        if(!rc) assert_service(0,0);
        else assert(!luna_svc_ready[0] && luna_svc_vid_flow[0]!=(500u<<8|4));
        assert(luna_svc_owned[0]); assert_service(1,3001);
        assert(luna_data.armed.installed && luna_data_qid==main_queue);
        assert(luna_svc_queue[1]==sibling_queue && main_alloc_writes==alloc_writes);
        /* A submitted but unconfirmed CAM write makes its SID a fallback
         * until virgin rows run out. Earlier faults leave it untried, and
         * later faults retain its confirmed GEM identity. */
        unsigned expected = luna_ds_crypto.state[4] == LUNA_DS_INSTALLING ? 2 : 0;
        invariants(); luna_services_sync(svc,2); assert_service(expected,0); assert_service(1,3001);
        assert(luna_svc_vid_flow[0] == (500u << 8 | luna_svc_flow(expected)));
        invariants(); all_clear(); cases++;
    }
}
static void gem_retire_faults(unsigned family)
{
    install_setup(family); assert(!luna_svc_install(0,8,0));
    steps=0; assert(!luna_svc_release_gem(0)); unsigned limit=steps;
    for(unsigned mode=1;mode<=3;mode++) for(unsigned fault=1;fault<=limit;fault++) {
        install_setup(family); assert(!luna_svc_install(0,8,0));
        unsigned sibling_q=luna_svc_qid(1), alloc_writes=main_alloc_writes;
        queued_pages[4]=5; queued_pages[5]=7;
        queued_pages[1]=3; queued_pages[3]=2;
        steps=0; fail_mode=mode; fail_at=fault;
        int rc=luna_svc_release_gem(0); fail_at=0;
        if(rc) assert(luna_svc_owned[0]);
        assert(!luna_svc_ready[0]); assert_service(1,3001);
        assert(queued_pages[5]==7 && queued_pages[1]==3 && queued_pages[3]==2);
        assert(luna_svc_qid(1)==sibling_q && luna_data.armed.installed);
        assert(luna_idle_owned[0] && luna_idle_ready[0] && main_alloc_writes==alloc_writes);
        assert(!luna_svc_release_gem(0)); assert(!luna_svc_owned[0]);
        invariants(); all_clear(); cases++;
    }
}
static void allocation_retire_faults(unsigned family)
{
    install_setup(family); assert(!luna_svc_install(0,8,0));
    steps=0; assert(!luna_idle_release(0)); unsigned limit=steps;
    for(unsigned mode=1;mode<=3;mode++) for(unsigned fault=1;fault<=limit;fault++) {
        install_setup(family); assert(!luna_svc_install(0,8,0));
        struct omci_vlan_service svc[2]={service(0,0,500),service(0,3001,400)};
        luna_svc_publish(svc,2); steps=0; fail_mode=mode; fail_at=fault;
        int rc=luna_idle_release(0); fail_at=0;
        if(rc) assert(luna_idle_owned[0]);
        assert(!luna_idle_ready[0] && !luna_svc_ready[0] && !luna_svc_ready[1]);
        assert(!luna_gpon_svc_flow(500) && !luna_gpon_svc_flow(400));
        assert(!luna_data_admitted); all_clear(); cases++;
    }
}
static void primary_bind_faults(unsigned family)
{
    for(unsigned existing=0;existing<2;existing++) {
        reset(family);
        if(existing) { assert(!luna_idle_install(1,1024)); assert(!luna_svc_install(1,9,0)); }
        steps=0; assert(!gpon_install_tcont(8,1024)); unsigned limit=steps;
        for(unsigned mode=1;mode<=3;mode++) for(unsigned fault=1;fault<=limit;fault++) {
            reset(family);
            if(existing) { assert(!luna_idle_install(1,1024)); assert(!luna_svc_install(1,9,0)); }
            unsigned before=main_alloc_writes;
            steps=0; fail_mode=mode; fail_at=fault;
            int rc=gpon_install_tcont(8,1024); fail_at=0;
            if(!rc) assert(luna_data.alloc_dirty && luna_data.queue_dirty);
            if(existing) {
                assert_service(1,0); assert(main_alloc_writes==before);
                assert(luna_data.tcont==9 && !luna_idle_owned[0]);
            }
            invariants(); assert(!luna_data_retire());
            if(existing) { assert_service(1,0); assert_idle(1,1024); }
            all_clear(); cases++;
        }
    }
}
static void primary_retire_faults(unsigned family)
{
    install_setup(family); steps=0; assert(!luna_data_retire()); unsigned limit=steps;
    for(unsigned mode=1;mode<=3;mode++) for(unsigned fault=1;fault<=limit;fault++) {
        install_setup(family); unsigned q=luna_svc_qid(1);
        unsigned pair=luna_data_qid;
        queued_pages[1]=5; queued_pages[3]=7; queued_pages[5]=9;
        steps=0; fail_mode=mode; fail_at=fault;
        int rc=luna_data_retire(); fail_at=0;
        if(rc) {
            assert(luna_data_dirty() && luna_data.queue_dirty);
            /* Even after scheduler removal, failed cleanup reserves the pair. */
            assert(!luna_svc_install(2,8,3003));
            assert(luna_svc_qid(2)!=pair && luna_svc_qid(2)!=pair+1);
            assert(!luna_svc_teardown(2));
        }
        assert_service(1,3001); assert_idle(0,0);
        assert(queued_pages[5]==9);
        assert(!luna_data_retire()); assert(!luna_data_dirty());
        assert(luna_svc_qid(1)==q && packed[PI_PON_SCH_QMAP][8]==BIT(q%swc->tcont_queue_max));
        assert_service(1,3001); all_clear(); cases++;
    }
}
static void shared_and_capacity(unsigned family)
{
    reset(family); assigned(1024); assigned(1025);
    assert(!luna_idle_install(1,1024)); assert(!luna_svc_install(0,9,0));
    primary(1024,3000); assert(luna_data.tcont==9 && !luna_idle_owned[0]);
    assert(!luna_svc_install(1,9,3001));
    unsigned q0=luna_svc_qid(0),q1=luna_svc_qid(1),before=main_alloc_writes;
    assert(!luna_data_retire()); assert_service(0,0); assert_service(1,3001);
    primary(1025,3002); assert(luna_data.tcont==8);
    assert(luna_svc_qid(0)==q0 && luna_svc_qid(1)==q1 && main_alloc_writes==before+1);
    assert(!luna_svc_release_gem(0)); assert_service(1,3001);
    assert(luna_idle_owned[1] && alloc_cam[9]==(BIT(16)|1024));
    invariants(); all_clear(); cases++;

    /* A whole physical group has one queue namespace across its T-CONTs. */
    reset(family); primary(1024,3000);
    unsigned capacity=swc->tcont_queue_max-2;
    for(unsigned i=0;i<capacity;i++) { assert(!luna_svc_install(i,8,i)); invariants(); }
    before=writes; assert(luna_svc_install(capacity,8,100)==-ENOSPC);
    assert(!luna_svc_owned[capacity] && writes==before);
    unsigned freed=luna_svc_qid(1); assert(!luna_svc_release_gem(1));
    assert(!luna_svc_install(1,8,100)); assert(luna_svc_qid(1)==freed);
    invariants(); all_clear(); cases++;

    reset(family); assert(!luna_idle_install(0,0)); assert(!luna_idle_install(1,1024));
    assert(luna_idle_install(2,0)==-EBUSY);
    struct omci_vlan_service svc[3]={service(0,0,500),service(0,3001,400),service(1024,3002,200)};
    luna_services_sync(svc,3); assert_service(0,0); assert_service(1,3001); assert_service(2,3002);
    svc[0].alloc_id=1024; luna_services_sync(svc,3);
    assert(luna_svc_tcont[0]==9 && luna_svc_tcont[1]==8); invariants();
    svc[2].gem_port=0; svc[2].alloc_id=0; luna_services_sync(svc,3);
    assert(!luna_svc_owned[0] && !luna_svc_owned[2]); assert_service(1,3001);
    all_clear(); cases++;
}
static void pending_and_foreign(unsigned family)
{
    for(unsigned flow=1;flow<=3;flow+=2) {
        install_setup(family); unsigned before=writes; pending_flow=flow;
        for(unsigned repeat=0;repeat<4;repeat++) {
            assert(luna_data_retire()==-EAGAIN); assert(writes==before);
            assert(luna_data.alloc_dirty && luna_data.queue_dirty && luna_data.gem_dirty);
            assert_service(1,3001); assert(queried_flows&(1ull<<flow));
        }
        pending_flow=-1; assert(!luna_data_retire()); assert_service(1,3001); all_clear(); cases++;
    }
    install_setup(family); assert(!luna_svc_install(0,8,0));
    unsigned before=writes; pending_flow=4;
    for(unsigned repeat=0;repeat<4;repeat++) {
        assert(luna_svc_release_gem(0)==-EAGAIN && writes==before);
        assert(luna_svc_owned[0] && !luna_svc_ready[0]);
        assert(luna_svc_install(2,8,0)==-EBUSY); assert_service(1,3001);
    }
    pending_flow=-1; assert(!luna_svc_release_gem(0)); assert_service(1,3001); all_clear(); cases++;
    install_setup(family); luna_omci.tx_idle=NULL; before=writes;
    assert(luna_data_retire()==-ENODEV && writes==before);
    assert(luna_svc_release_gem(3001)==-ENODEV && writes==before); all_clear(); cases++;

    reset(family); assert(!luna_idle_install(0,1024));
    unsigned base=luna_tcont_phys_qid(8);
    chip.scratch_phys_qid=base; chip.omcc_phys_qid=base+1;
    assert(!luna_svc_install(0,8,0)); assert(luna_svc_qid(0)==base+2);
    assert(!luna_svc_teardown(0));
    packed[PI_PON_SCH_QMAP][8]=BIT(4);
    assert(!luna_svc_install(0,8,1)); assert(luna_svc_qid(0)==base+2);
    assert(luna_idle_release(1024)==-EBUSY);
    assert(packed[PI_PON_SCH_QMAP][8]==BIT(4) && luna_idle_owned[0]);
    packed[PI_PON_SCH_QMAP][8]=0; all_clear(); cases++;
}
static void allocation_reconciliation(unsigned family)
{
    reset(family);
    assigned(0);
    assigned(1024);
    assigned(luna_ploam.onu_id);
    luna_idle_tconts_sync();
    assert_idle(0, 0);
    assert_idle(1, 1024);
    assert(!luna_idle_holds(luna_ploam.onu_id));

    struct omci_vlan_service svc[2] = {
        service(0, 2000, 500), service(0, 2001, 400)
    };
    luna_services_sync(svc, 2);
    primary(0, 2002);
    unsigned before = writes;
    luna_idle_tconts_sync();
    luna_services_sync(svc, 2);
    assert(writes == before);

    /* Dropping one GEM leaves the allocation and its remaining services. */
    luna_services_sync(svc, 1);
    assert_service(0, 2000);
    assert(!luna_svc_owned[1]);
    assert_idle(0, 0);
    assert(luna_data.armed.installed);
    assert(!luna_data_retire());

    /* PLOAM withdrawal removes the last users before the allocation. */
    luna_ploam.data_alloc_assigned[0] &= ~BIT(0);
    luna_idle_tconts_sync();
    assert_empty(0);
    assert_idle(1, 1024);
    assert(!luna_gpon_svc_flow(500) && !luna_gpon_svc_flow(400));

    /* Fill the ledger, retain identities at exhaustion, then reuse a slot. */
    for (unsigned a = 1025; a <= 1032; a++)
        assigned(a);
    luna_idle_tconts_sync();
    assert(!luna_idle_holds(1032));
    for (unsigned a = 1024; a < 1032; a++)
        assert(luna_idle_holds(a));
    luna_ploam.data_alloc_assigned[1027 / 32] &= ~BIT(1027 % 32);
    luna_idle_tconts_sync();
    assert(!luna_idle_holds(1027) && luna_idle_holds(1032));
    invariants();
    assert(!gpon_alloc_cam_clear_others(GPON_OMCC_TCONT));
    all_clear();
    cases++;
}

static void foreign_bindings(unsigned family)
{
    reset(family);
    alloc_cam[8] = BIT(16) | 3000;
    packed[PI_PON_SCH_QMAP][9] = BIT(3);
    assert(!gpon_install_tcont(8, 1024));
    assert(luna_data.tcont == 10);
    assert(alloc_cam[8] == (BIT(16) | 3000));
    assert(packed[PI_PON_SCH_QMAP][9] == BIT(3));
    assert(!luna_idle_owned[0] && !luna_idle_owned[1]);
    assert(!luna_data_retire());
    assert(!luna_idle_retire_all());
    assert(alloc_cam[8] == (BIT(16) | 3000));
    assert(packed[PI_PON_SCH_QMAP][9] == BIT(3));
    alloc_cam[8] = packed[PI_PON_SCH_QMAP][9] = 0;
    all_clear();

    reset(family);
    alloc_cam[8] = BIT(16) | 1024;
    assert(gpon_install_tcont(8, 1024) == -EBUSY);
    assert(!writes && !luna_data_dirty());
    for (unsigned i = 0; i < LUNA_IDLE_TCONT_N; i++)
        assert(!luna_idle_owned[i]);
    alloc_cam[8] = 0;
    all_clear();
    cases += 2;
}

static void omci_only_grant_retained(unsigned family)
{
    struct omci_onu onu = {
        .cap.tcont_n = 2,
        .tcont_alloc = { 1024, 2048 },
        .tcont_alloc_written = BIT(0) | BIT(1),
        .alloc_by_omci = true,
    };

    reset(family);
    luna_omci.onu = &onu;
    primary(1024, 2002);
    assert(!luna_data_retire());
    unsigned before = writes;
    luna_idle_tconts_sync();
    assert_idle(0, 1024);
    assert(writes == before && !luna_idle_holds(2048));

    onu.tcont_alloc_written &= ~BIT(0);
    luna_idle_tconts_sync();
    assert_empty(0);

    primary(2048, 2003);
    assert(!luna_data_retire());
    onu.alloc_by_omci = false;
    luna_idle_tconts_sync();
    assert_empty(0);
    all_clear(); cases++;
}

static void encrypted_services(unsigned family)
{
    reset(family);
    luna_ds_encrypt_port(223, true);
    assert(!luna_idle_install(0, 1024));
    assert(!luna_svc_install(0, 8, 223));
    assert_service(0, 223);
    assert(gtc_regs[(GPON_GTC_DS_TRAFFIC_CFG + 4 * 4) / 4] == 0x12);
    assert(!luna_svc_install(1, 8, 224));
    luna_ds_encrypt_port(223, false);
    assert(gtc_regs[(GPON_GTC_DS_TRAFFIC_CFG + 4 * 4) / 4] == 2);
    luna_ds_encrypt_port(224, true);
    assert(gtc_regs[(GPON_GTC_DS_TRAFFIC_CFG + 5 * 4) / 4] == 0x12);
    luna_ds_crypto_reset();
    assert(!luna_ds_crypto_ready);
    assert(!luna_ds_crypto_reconcile() && luna_ds_crypto_ready);
    assert(gtc_regs[(GPON_GTC_DS_TRAFFIC_CFG + 5 * 4) / 4] == 2);
    assert(!luna_idle_retire_all());
    all_clear(); cases++;
}

static void full_flow_pool(void)
{
    /* The 8-queue family can exercise all 60 flow slots. This is a geometry
     * test, not a claim that the HG1 has 60 available physical data queues. */
    reset(1);
    primary(1024, 3000);
    for (unsigned a = 1; a < LUNA_IDLE_TCONT_N; a++)
        assert(!luna_idle_install(a, 1024 + a));
    struct omci_vlan_service svc[LUNA_SVC_N + 1];
    unsigned a = 0;
    for (unsigned i = 0; i < LUNA_SVC_N; i++) {
        int rc;
        while ((rc = luna_svc_install(i, 8 + a, i)) == -ENOSPC) {
            a++;
            assert(a < LUNA_IDLE_TCONT_N);
        }
        assert(!rc);
        svc[i] = service(1024 + a, i, 100 + i);
    }
    luna_svc_publish(svc, LUNA_SVC_N);
    svc[0].vid = 650;
    svc[LUNA_SVC_N] = service(1024, 4000, 700);
    unsigned before = writes;
    luna_services_sync(svc, ARRAY_SIZE(svc));
    assert(luna_svc_vid_flow[0] == (650u << 8 | 4));
    assert(writes == before);
    for (unsigned i = 0; i < LUNA_SVC_N; i++)
        assert_service(i, i);
    invariants();
    all_clear();
    cases++;
}

static void pages_pending(unsigned family)
{
    for (unsigned flow = 1; flow <= 4; flow++) {
        if (flow == 2) continue;
        install_setup(family);
        assert(!luna_svc_install(0, 8, 223));
        unsigned q = flow == 4 ? luna_svc_qid(0) : luna_data_qid;
        u32 stamp = gtc_regs[(0x200 + flow * 4) / 4];
        u32 qmap = packed[PI_PON_SCH_QMAP][8];
        queued_pages[flow] = 5;
        inflight_pages[flow] = 1;
        queued_pages[5] = 7;
        for (unsigned repeat = 0; repeat < 4; repeat++) {
            int rc = flow == 4 ? luna_svc_teardown(0) : luna_data_retire();
            assert(rc == -EAGAIN && !queued_pages[flow]);
            assert(gtc_regs[(0x200 + flow * 4) / 4] == stamp);
            assert(packed[PI_PON_SCH_QMAP][8] == qmap);
            assert(page_queries & (1ull << flow));
            assert(flow == 4 ? luna_svc_owned[0] : luna_data.queue_dirty);
            assert(!luna_svc_install(2, 8, 224));
            assert(luna_svc_qid(2) != q);
            if (flow != 4) assert(luna_svc_qid(2) != q + 1);
            assert(!luna_svc_teardown(2));
            assert(queued_pages[5] == 7);
        }
        inflight_pages[flow] = 0;
        assert(!(flow == 4 ? luna_svc_teardown(0) : luna_data_retire()));
        assert_service(1, 3001);
        all_clear(); cases++;
    }

    /* A pair remains reserved when a scheduler write or a setting change has
     * left its second bit clear. That bit is not an occupancy indication. */
    install_setup(family);
    unsigned q = luna_data_qid;
    ctrl_queue = false;
    packed[PI_PON_SCH_QMAP][8] &= ~BIT((q + 1) % swc->tcont_queue_max);
    queued_pages[3] = 9;
    unsigned before = drains[q + 1];
    assert(!luna_data_retire());
    assert(!queued_pages[3] && drains[q + 1] == before + 1);
    assert_service(1, 3001);
    all_clear(); cases++;
}

static void omcc_shared_pages(unsigned family)
{
    reset(family);
    luna_data.armed.alloc = luna_ploam.onu_id;
    luna_data.armed.gem = 223;
    luna_data.armed.installed = luna_data.armed.rides_omcc = true;
    luna_data.gem_dirty = luna_data.sid_dirty = luna_data.stamp_dirty = true;
    luna_data_admitted = true;
    luna_data_qid = GPON_OMCC_PHYS_QID;
    assert(!luna_ds_port_install(1, 223, 2));
    gtc_regs[0x204 / 4] = gtc_regs[0x20c / 4] = 223;
    packed[PI_PON_SIDVALID][0] = packed[PI_PON_SIDVALID][1] =
        packed[PI_PON_SIDVALID][3] = 1;
    packed[PI_PON_SID2QID][0] = packed[PI_PON_SID2QID][1] =
        packed[PI_PON_SID2QID][3] = GPON_OMCC_PHYS_QID;
    queued_pages[0] = 12; queued_pages[1] = 3; queued_pages[3] = 2;
    assert(luna_data_retire() == -EAGAIN);
    assert(gtc_regs[0x204 / 4] == 223 && gtc_regs[0x20c / 4] == 223);
    queued_pages[1] = 0;
    assert(luna_data_retire() == -EAGAIN);
    assert(luna_data.stamp_dirty && luna_data.gem_dirty);
    assert(gtc_regs[0x204 / 4] == 223 && gtc_regs[0x20c / 4] == 223);
    queued_pages[3] = 0;
    assert(!luna_data_retire() && !luna_data_dirty());
    assert(queued_pages[0] == 12 && packed[PI_PON_SIDVALID][0] == 1);
    assert(!(page_queries & 1));
    for (unsigned i = 0; i < 128; i++) assert(!drains[i]);
    all_clear(); cases++;
}

static void retirement_geometry(unsigned family)
{
    for (unsigned shape = 0; shape < 10; shape++) {
        install_setup(family);
        unsigned q = luna_data_qid, omcc = chip.omcc_phys_qid;
        unsigned scratch = chip.scratch_phys_qid, n = chip.tcont_queue_max;
        unsigned before = writes;
        switch (shape) {
        case 0: luna_data_qid = luna_tcont_phys_qid(8) + n - 1; break;
        case 1: luna_data_qid = luna_tcont_phys_qid(8) - 1; break;
        case 2: chip.omcc_phys_qid = q; break;
        case 3: chip.omcc_phys_qid = q + 1; break;
        case 4: chip.scratch_phys_qid = q; break;
        case 5: chip.scratch_phys_qid = q + 1; break;
        case 6: luna_data_qid = luna_svc_qid(1); break;
        case 7: luna_data.alloc_dirty = false; break;
        case 8: luna_data.armed.rides_omcc = true; break;
        case 9: chip.tcont_queue_max = 0; break;
        }
        assert(luna_data_retire() == -EINVAL);
        assert(writes == before && luna_data.queue_dirty);
        luna_data_qid = q; chip.omcc_phys_qid = omcc;
        chip.scratch_phys_qid = scratch; chip.tcont_queue_max = n;
        luna_data.alloc_dirty = true; luna_data.armed.rides_omcc = false;
        all_clear(); cases++;
    }
}

static void offload_retirement(unsigned family)
{
    install_setup(family);
    unsigned before = writes;
    offload_status = -EAGAIN;
    assert(luna_svc_install(0, 8, 223) == -EAGAIN);
    assert(writes == before && !luna_svc_owned[0]);
    /* Closure completes after the attempt, before end-of-poll reconciliation.
     * Its acknowledgement must survive until the unowned service retries. */
    offload_status = 0;
    luna_data_offload_reconcile();
    assert(!offload_resumes);
    assert(!luna_svc_install(0, 8, 223));
    luna_data_offload_reconcile();
    assert(offload_resumes == 1);
    all_clear(); cases++;

    install_setup(family);
    before = writes; offload_status = -EIO;
    for (unsigned repeat = 0; repeat < 4; repeat++) {
        assert(luna_svc_install(0, 8, 223) == -EIO);
        luna_data_offload_reconcile();
        assert(writes == before && !luna_svc_owned[0] && !offload_resumes);
    }
    offload_status = 0;
    assert(!luna_svc_install(0, 8, 223));
    all_clear(); cases++;

    for (unsigned main = 0; main < 2; main++) {
        install_setup(family);
        assert(!luna_svc_install(0, 8, 223));
        unsigned f = main ? 1 : 4;
        queued_pages[f] = 5;
        unsigned before = writes;
        for (unsigned repeat = 0; repeat < 4; repeat++) {
            offload_status = repeat & 1 ? -EIO : -EAGAIN;
            assert((main ? luna_data_retire() : luna_svc_teardown(0)) == offload_status);
            assert(writes == before && queued_pages[f] == 5);
            assert(packed[PI_PON_SIDVALID][f] == 1);
            assert(main ? luna_data.gem_dirty : luna_svc_owned[0]);
        }
        offload_status = 0;
        assert(!(main ? luna_data_retire() : luna_svc_teardown(0)));
        assert(!queued_pages[f]); all_clear(); cases++;
    }
    install_setup(family);
    luna_data_offload_reconcile();
    assert(offload_resumes == 1);
    luna_omci.offload_vid_hold = true;
    before = offload_queries;
    for (unsigned poll = 0; poll < 3; poll++) {
        luna_data_offload_reconcile();
        assert(offload_resumes == 1 && offload_queries == before + poll + 1);
    }
    luna_omci.offload_vid_hold = false;
    luna_aes_recovery_hold=true;
    before=offload_queries;
    for(unsigned poll=0;poll<5;poll++) {
        luna_data_offload_reconcile();
        assert(offload_resumes==1 && offload_queries==before+poll+1);
    }
    luna_aes_recovery_hold=false;
    luna_svc_ready[1] = false;
    before = offload_queries;
    luna_data_offload_reconcile();
    assert(offload_resumes == 1 && offload_queries == before + 1);
    luna_svc_ready[1] = true;
    luna_idle_ready[0] = false;
    luna_data_offload_reconcile();
    assert(offload_resumes == 1 && offload_queries == before + 2);
    luna_idle_ready[0] = true;
    luna_data_admitted = false;
    luna_data_offload_reconcile();
    assert(offload_resumes == 1 && offload_queries == before + 3);
    luna_omci.offload = NULL;
    luna_data_offload_reconcile();
    assert(offload_queries == before + 3);
    all_clear(); cases++;
}

static void invalid_geometry(void)
{
    for (unsigned shape = 0; shape < 6; shape++) {
        reset(0);
        switch (shape) {
        case 0: chip.tcont_group = 0; break;
        case 1: chip.tcont_group = 33; break;
        case 2: chip.tcont_queue_max = 0; break;
        case 3: chip.tcont_queue_max = 33; break;
        case 4: chip.sch_qmap_bits = 8; break;
        case 5: chip.tcont_group = 1; break;
        }
        assert(luna_pick_queue(8, true) == -EINVAL);
        assert(luna_idle_install(0, 1024) == -EBUSY);
        assert(!writes && !luna_idle_owned[0]);
        cases++;
    }
}

static void packet_policy_resources(unsigned family)
{
    reset(family);
    luna_packet_enabled=true; packet_alloc=1000;
    assert(!luna_alloc_acquire(1000));
    assert(!luna_svc_install(0,8,500));
    packet_flows=1ull<<4;
    unsigned before=writes;
    luna_idle_tconts_sync();
    assert(writes==before && packet_flows==(1ull<<4));
    assert_idle(0,1000); assert_service(0,500);
    luna_data_admitted=true;
    before=offload_queries;
    luna_data_offload_reconcile();
    assert(!offload_resumes && offload_queries==before+1);
    /* Withdrawing the OMCI allocation first revokes packet admission. A
     * pending CPU descriptor keeps its owned GEM and allocation reserved. */
    packet_alloc=-1; pending_flow=4;
    luna_idle_tconts_sync();
    assert(!packet_flows && luna_idle_owned[0] && luna_svc_owned[0]);
    pending_flow=-1; luna_idle_tconts_sync();
    assert_empty(0); all_clear(); cases++;
}

static void assert_downstream_slot(unsigned i, u16 gem, u8 attributes)
{
    unsigned flow=luna_svc_flow(i);
    assert(luna_svc_owned[i] && luna_svc_downstream[i] && luna_svc_ready[i]);
    assert(luna_svc_gem[i]==gem && !luna_svc_tcont[i] && !luna_svc_queue[i]);
    assert(gem_cam[flow]==(BIT(16)|gem));
    assert((gtc_regs[(GPON_GTC_DS_TRAFFIC_CFG+4*flow)/4]&0x1f)==
           (attributes|(luna_ds_encrypted(gem)?16:0)));
    assert(!packed[PI_PON_SIDVALID][flow] && !packed[PI_PON_SID_Q_MAP_DS][flow]);
    assert(!gtc_regs[(0x200+flow*4)/4]);
}

static void assert_downstream(unsigned i, u16 gem, u8 attributes)
{
    assert_downstream_slot(i, gem, attributes);
    assert(!main_alloc_writes && !fences);
}

static void downstream_resources(unsigned family)
{
    reset(family);
    luna_ds_encrypt_port(0,true);
    assert(!luna_svc_downstream_install(0,0,2));
    assert_downstream(0,0,2);
    unsigned limit=steps;
    for(unsigned mode=1;mode<=3;mode++) for(unsigned fault=1;fault<=limit;fault++) {
        reset(family); luna_ds_encrypt_port(0,true);
        packed[PI_PON_SID_Q_MAP_DS][4]=3;
        fail_mode=mode; fail_at=fault;
        int rc=luna_svc_downstream_install(0,0,2);fail_at=0;
        if(!rc) assert_downstream(0,0,2);
        if(luna_svc_owned[0]) {
            unsigned before=writes;
            assert(luna_svc_downstream_install(1,0,2)==-EADDRINUSE);
            assert(writes==before && !luna_svc_owned[1]);
        } else assert(!gem_cam[4] && !writes);
        assert(!luna_svc_teardown(0));
        assert(!luna_svc_owned[0] && !luna_svc_downstream[0] && !gem_cam[4]);
        assert(!luna_svc_downstream_install(0,0,2));assert_downstream(0,0,2);
        assert(!luna_idle_retire_all()); all_clear(); cases++;
    }
    reset(family); assert(!luna_svc_downstream_install(0,4095,3));
    packet_flows=1ull<<4;steps=0;
    assert(!luna_svc_teardown(0));limit=steps;
    for(unsigned mode=1;mode<=3;mode++) for(unsigned fault=1;fault<=limit;fault++) {
        reset(family);assert(!luna_svc_downstream_install(0,4095,3));
        packet_flows=1ull<<4;steps=0;fail_mode=mode;fail_at=fault;
        int rc=luna_svc_teardown(0);fail_at=0;
        assert(!packet_flows && !luna_svc_ready[0]);
        if(rc) assert(luna_svc_owned[0] && luna_svc_downstream[0]);
        assert(!luna_svc_teardown(0));all_clear();cases++;
    }
    reset(family);
    for(unsigned i=0;i<LUNA_SVC_N;i++) {
        assert(!luna_svc_downstream_install(i,1000+i,i&1?3:2));
        assert_downstream(i,1000+i,i&1?3:2);
    }
    for(unsigned a=0;a<LUNA_IDLE_TCONT_N;a++) assert(!luna_idle_owned[a]);
    assert(luna_pick_queue(8,false)==luna_tcont_phys_qid(8));
    assert(!luna_idle_install(0,1024));
    assert(!luna_idle_release(1024));
    for(unsigned i=0;i<LUNA_SVC_N;i++) assert(luna_svc_owned[i] && luna_svc_ready[i]);
    all_clear();cases++;
    /* Reception persists until the upstream allocation and a queue exist. */
    reset(family);assert(!luna_svc_downstream_install(0,500,2));
    struct omci_vlan_service svc=service(1000,500,100);
    luna_services_sync(&svc,1);assert_downstream(0,500,2);
    assert(!luna_idle_install(0,1000));
    unsigned base=luna_tcont_phys_qid(8);
    u32 full=swc->tcont_queue_max==32?~0u:255;
    packed[PI_PON_SCH_QMAP][8]=full;
    luna_services_sync(&svc,1);assert(luna_svc_downstream[0] && !packed[PI_PON_SIDVALID][4]);
    packed[PI_PON_SCH_QMAP][8]=0;
    luna_services_sync(&svc,1);assert(!luna_svc_downstream[0]);assert_service(0,500);
    assert(luna_svc_queue[0]==base);all_clear();cases++;
    /* Unowned CAM identities and valid upstream SIDs are never overwritten. */
    for(unsigned shape=0;shape<6;shape++) {
        reset(family);
        switch(shape) {
        case 0: gem_cam[4]=BIT(16)|555;break;
        case 1: gem_cam[90]=BIT(16)|500;break;
        case 2: packed[PI_PON_SIDVALID][4]=1;break;
        case 3: luna_data.gem_dirty=true;luna_data.armed.gem=500;break;
        case 4: luna_ds_crypto.state[90]=LUNA_DS_INSTALLING;luna_ds_crypto.port[90]=500;break;
        case 5: offload_status=-EAGAIN;break;
        }
        assert(luna_svc_downstream_install(0,500,2)<0);
        assert(!writes && !luna_svc_owned[0]);cases++;
    }
    reset(family);
    assert(luna_svc_downstream_install(0,7,2)==-EINVAL);
    assert(luna_svc_downstream_install(60,100,2)==-EINVAL);
    assert(luna_svc_downstream_install(0,4096,2)==-EINVAL);
    assert(luna_svc_downstream_install(0,500,4)==-EINVAL);
    assert(!writes);all_clear();cases++;
}

static void downstream_handoff_capacity(unsigned family)
{
    /* Two receiving GEMs must not both surrender their CAM owner for the
     * same last queue. Request order may differ from their flow-slot order. */
    for (unsigned reverse = 0; reverse < 2; reverse++)
        for (unsigned last = 0; last < 2; last++) {
            reset(family);
            for (unsigned i = 0; i < 2; i++)
                assert(!luna_svc_downstream_install(i, 500 + i, 2));
            assert(!luna_idle_install(0, 1000));
            unsigned bit = last ? swc->tcont_queue_max - 1 : 0;
            unsigned next = last ? bit - 1 : 1;
            unsigned winner = reverse, waiting = 1 - winner;
            unsigned base = luna_tcont_phys_qid(8);
            u32 full = swc->tcont_queue_max == 32 ? ~0u : 255;
            u32 foreign = full & ~BIT(bit);
            struct omci_vlan_service svc[2] = {
                service(1000, 500 + winner, 100),
                service(1000, 500 + waiting, 200),
            };
            packed[PI_PON_SCH_QMAP][8] = foreign;
            packet_flows = (1ull << 4) | (1ull << 5);
            luna_services_sync(svc, ARRAY_SIZE(svc));
            assert_service(winner, 500 + winner);
            assert(luna_svc_queue[winner] == base + bit);
            assert(luna_svc_owned[waiting] && luna_svc_downstream[waiting] &&
                   luna_svc_ready[waiting] && luna_svc_gem[waiting] == 500 + waiting);
            assert(gem_cam[4 + waiting] == (BIT(16) | (500 + waiting)));
            assert(!packed[PI_PON_SIDVALID][4 + waiting]);
            assert(packet_flows == (1ull << (4 + waiting)));
            assert(packed[PI_PON_SCH_QMAP][8] == full);

            /* A full queue group is stable, including the still-admitted
             * receive path. Existing upstream VLAN publication still updates. */
            unsigned before = writes;
            svc[0].vid = 101;
            luna_services_sync(svc, ARRAY_SIZE(svc));
            assert(writes == before && luna_svc_ready[waiting]);
            assert(packet_flows == (1ull << (4 + waiting)));
            assert(luna_svc_vid_flow[0] == (101u << 8 | (4 + winner)));

            /* Releasing another queue upgrades only the waiting GEM, keeping
             * both wire identities on their original flow slots. */
            foreign &= ~BIT(next);
            packed[PI_PON_SCH_QMAP][8] &= ~BIT(next);
            luna_services_sync(svc, ARRAY_SIZE(svc));
            assert_service(winner, 500 + winner);
            assert_service(waiting, 500 + waiting);
            assert(luna_svc_queue[winner] == base + bit);
            assert(luna_svc_queue[waiting] == base + next);
            assert(!packet_flows && packed[PI_PON_SCH_QMAP][8] == full);
            invariants();
            packed[PI_PON_SCH_QMAP][8] &= ~foreign;
            all_clear();
            cases++;
        }

    /* A new GEM at the front of a request list cannot acquire a full flow
     * pool. It must not prevent a later, already-owned GEM from upgrading. */
    for (unsigned edge = 0; edge < 2; edge++) {
        reset(family);
        for (unsigned i = 0; i < LUNA_SVC_N; i++)
            assert(!luna_svc_downstream_install(i, 1000 + i, 2));
        assert(!luna_idle_install(0, 2000));
        unsigned selected = edge ? LUNA_SVC_N - 1 : 0;
        struct omci_vlan_service svc[2] = {
            service(2000, 3000, 100), service(2000, 1000 + selected, 200),
        };
        luna_services_sync(svc, ARRAY_SIZE(svc));
        assert_service(selected, 1000 + selected);
        for (unsigned i = 0; i < LUNA_SVC_N; i++) {
            assert(luna_svc_owned[i] && luna_svc_ready[i] && luna_svc_gem[i] == 1000 + i);
            assert(luna_svc_downstream[i] == (i != selected));
            assert(gem_cam[4 + i] == (BIT(16) | (1000 + i)));
        }
        all_clear();
        cases++;
    }
}

static void receive_only_admission(unsigned family)
{
    struct luna_rx_binding binding;
    reset(family);
    luna_activation_ready=true;huawei_failed=false;luna_aes_faults=0;
    luna_data_admitted=luna_receive_admitted=false;
    assert(!luna_gpon_data_ready()&&!luna_gpon_receive_ready());
    assert(!luna_svc_downstream_install(0,500,2));
    luna_receive_admitted=true;
    assert(luna_gpon_receive_ready()&&!luna_gpon_data_ready());
    luna_loss_held = true;
    assert(!luna_gpon_receive_ready());
    assert(luna_svc_owned[0] && luna_svc_ready[0]);
    luna_loss_held = false;
    assert(luna_gpon_receive_ready());
    luna_activation_ready=false;assert(!luna_gpon_receive_ready());
    luna_activation_ready=true;huawei_failed=true;assert(!luna_gpon_receive_ready());
    huawei_failed=false;luna_aes_faults=1;assert(!luna_gpon_receive_ready());
    luna_aes_faults=0;assert(rx_snapshot_now(4,&binding));
    luna_aes_recovery_hold=true;assert(!luna_gpon_receive_ready());
    luna_aes_recovery_hold=false;assert(luna_gpon_receive_ready());
    offload_status=-EAGAIN;
    assert(luna_svc_teardown(0)==-EAGAIN);
    assert(luna_svc_owned[0]&&!luna_svc_ready[0]);
    assert(!luna_gpon_rx_validate(&binding)&&!rx_snapshot_now(4,&binding));
    assert(!luna_gpon_receive_ready()&&!luna_ds_crypto_ready);
    assert(!luna_ds_crypto_reconcile()&&!rx_snapshot_now(4,&binding));
    offload_status=0;assert(!luna_svc_teardown(0));
    assert(luna_ds_crypto_ready&&!luna_svc_owned[0]);
    luna_receive_admitted=false;
    luna_data_admitted=true;luna_receive_admitted=true;
    luna_data_suspend();assert(!luna_gpon_data_ready()&&!luna_gpon_receive_ready());
    all_clear();cases++;
}

/* Exercise both production allocation paths against the same CAM. A GEM
 * changing its Alloc-ID or direction can return to its former receive SID. */
static void auxiliary_sid_history(unsigned family)
{
    struct omci_vlan_service svc = service(0, 0, 100);
    reset(family);
    assigned(0);
    assert(!luna_idle_install(0, 0));
    luna_services_sync(&svc, 1);
    assert_service(0, 0);
    struct luna_rx_binding original, after;
    luna_receive_admitted = true;
    assert(rx_snapshot_now(4, &original));
    assert(luna_svc_vid_flow[0] == (100u << 8 | 4));
    unsigned reads = cam_reads;
    assert(luna_svc_pick_bidirectional(555) == 1 && cam_reads == reads + 1);
    svc.gem_port = 555;
    luna_services_sync(&svc, 1);
    assert(!luna_svc_owned[0]);
    assert_service(1, 555);
    luna_services_sync(NULL, 0);
    luna_ds_crypto_reset();
    assert(!luna_svc_downstream_assign(0, 2));
    assert_downstream_slot(0, 0, 2);
    assert(!luna_svc_downstream_assign(555, 2));
    assert_downstream_slot(1, 555, 2);
    luna_services_sync(&svc, 1);
    assert_service(1, 555);
    assert_downstream_slot(0, 0, 2);

    /* Reuse by the same GEM preserves the SID. It cannot convey which
     * VLAN policy applied to a descriptor completed after the change. */
    svc = service(0, 0, 200);
    luna_services_sync(&svc, 1);
    assert_service(0, 0);
    assert(luna_svc_vid_flow[0] == (200u << 8 | 4));
    assert(!luna_gpon_rx_validate(&original));
    assert(rx_snapshot_now(4, &after) && luna_gpon_rx_validate(&after));
    cases++;

    reset(family);
    for (unsigned i = 0; i < LUNA_SVC_N; i++) {
        assert(!luna_svc_downstream_assign(1000 + i, 2));
        assert_downstream_slot(i, 1000 + i, 2);
        assert(!luna_svc_teardown(i));
    }
    for (unsigned i = 0; i < LUNA_SVC_N; i++) {
        assert(!luna_svc_downstream_assign(2000 + i, 2));
        assert_downstream_slot(i, 2000 + i, 2);
    }
    assert(luna_svc_downstream_assign(3000, 2) == -EBUSY);
    assert(!luna_svc_teardown(19));
    assert(!luna_svc_downstream_assign(3000, 2));
    assert_downstream_slot(19, 3000, 2);
    cases++;
}

static void uncertain_cam_history(unsigned family)
{
    unsigned attempted_step;
    reset(family);
    assert(!luna_svc_downstream_install(0, 401, 2));
    attempted_step = last_port_cam_step;
    for (unsigned mode = 1; mode <= 3; mode++) {
        reset(family);
        offload_status = -EAGAIN;
        assert(luna_svc_downstream_install(0, 401, 2) == -EAGAIN);
        assert(luna_svc_slot_preference(0, 401) == LUNA_SVC_UNTRIED);
        offload_status = 0;
        steps = 0;
        fail_mode = mode;
        fail_at = attempted_step;
        assert(luna_svc_downstream_install(0, 401, 2) < 0);
        assert(luna_svc_owned[0] && !luna_svc_ready[0]);
        assert(luna_svc_slot_preference(0, 401) == LUNA_SVC_RECYCLED);
        fail_at = 0;
        assert(!luna_svc_teardown(0));
        assert(!luna_svc_downstream_assign(401, 2));
        assert_downstream_slot(1, 401, 2);
        cases++;
    }

    reset(family);
    assert(!luna_svc_downstream_assign(500, 2));
    assert(!luna_svc_teardown(0));
    gem_cam[4] = BIT(16) | 777;      /* An independently occupied former slot. */
    packed[PI_PON_SIDVALID][5] = 1;  /* Untracked upstream classifier owner. */
    assert(!luna_svc_downstream_assign(500, 2));
    assert_downstream_slot(2, 500, 2);
    assert(gem_cam[4] == (BIT(16) | 777) && packed[PI_PON_SIDVALID][5]);
    cases++;

    reset(family);
    assigned(0);
    assert(!luna_idle_install(0, 0));
    struct omci_vlan_service svc = service(0, 500, 100);
    luna_services_sync(&svc, 1);
    assert_service(0, 500);
    luna_services_sync(NULL, 0);
    gem_cam[4] = BIT(16) | 777;
    packed[PI_PON_SIDVALID][5] = 1;
    unsigned before = writes;
    fail_at = steps + 1;
    luna_services_sync(&svc, 1);
    assert(writes == before && !luna_svc_owned[0] && !luna_svc_owned[2]);
    fail_at = 0;
    gem_cam[4] = BIT(16) | 500;
    luna_services_sync(&svc, 1);
    assert(writes == before && !luna_svc_owned[2]); /* Foreign copy of the requested GEM. */
    gem_cam[4] = BIT(16) | 777;
    unsigned reads = cam_reads;
    assert(luna_svc_pick_bidirectional(500) == 2 && cam_reads == reads + 3);
    luna_services_sync(&svc, 1);
    assert_service(2, 500);
    reads = cam_reads;
    luna_services_sync(&svc, 1);
    assert(cam_reads == reads);
    assert(gem_cam[4] == (BIT(16) | 777) && packed[PI_PON_SIDVALID][5]);
    cases++;
}

int main(void)
{
    for(unsigned family=0;family<3;family++) {
        warm_identity_stages(family);
        auxiliary_sid_history(family);
        uncertain_cam_history(family);
        receive_only_admission(family);
        downstream_handoff_capacity(family);
        downstream_resources(family); allocation_faults(family); gem_install_faults(family); gem_retire_faults(family);
        allocation_retire_faults(family); primary_bind_faults(family); primary_retire_faults(family);
        shared_and_capacity(family); pending_and_foreign(family);
        service_vid_lookup(family);
        allocation_reconciliation(family); foreign_bindings(family); omci_only_grant_retained(family);
        encrypted_services(family);
        pages_pending(family); omcc_shared_pages(family); retirement_geometry(family);
        offload_retirement(family);
        packet_policy_resources(family);
    }
    puts("Warm identity staging: 18 first-failure and retry paths across three queue geometries passed");
    full_flow_pool(); invalid_geometry();
#ifndef HG1_SERVICE_MIPS
    printf("GPON shared allocation ownership: %u fault and recovery cases passed\n",cases);
#else
    puts("GPON shared allocation ownership: MIPS fault and recovery cases passed");
#endif
    return 0;
}
