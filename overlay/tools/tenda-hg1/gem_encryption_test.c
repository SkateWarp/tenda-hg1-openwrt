/* SPDX-License-Identifier: GPL-2.0-only */
/* Production PLOAM decoder and Luna driver, with a synthetic register/CAM
 * boundary. No physical AES engine, live subscriber identity or key material. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "gpon_ploam.h"
#include "gpon_sn.h"

#define BIT(n) (1u << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define READ_ONCE(a) (a)
#define WRITE_ONCE(a, b) ((a) = (b))
#define GPON_GTC_DS_TRAFFIC_CFG 0x1400
#define DS_TRAFFIC_CFG_STRIDE 4
#define DS_TRAFFIC_IS_OMCI BIT(2)
#define GPON_GTC_DS_ONU_ID_STATUS 0x00
#define GPON_GTC_US_ONU_ID 0x04
#define LUNA_CAM_PORT 1
#define GPON_GTC_CAM_OP_CLEAN 0
#define CHECK(x) do { checks++; assert(x); } while (0)

static u32 cam[128], regs[1536];
static u32 luna_aes_faults;
static bool luna_aes_recovery_hold;
static bool luna_loss_held;
static bool luna_aes_arm_valid, luna_aes_parked;
static unsigned steps, fault_at, fault_mode, writes, checks, cases, tx_count;
static unsigned gate_calls;
static int gate_error;
static bool lookup_open;
static bool gate_error_once, cam_read_seen[128];
/* Real gate/retirement callbacks run in the offload suite. This boundary
 * tests refusal before the production CAM/attribute operations. */
static int luna_data_offload_block(void)
{
    gate_calls++;
    if(gate_error) { int error=gate_error;if(gate_error_once)gate_error=0;return error; }
    lookup_open=false;return 0;
}
static u8 last_tx[GPON_PLOAM_US_LEN];
static bool luna_data_admitted, luna_activation_ready;
/* Fail CAM commands before/after effect, or silently drop a write. Plain
 * MMIO has no error return: only its readback can reveal a dropped write. */
static bool fault(void) { return ++steps == fault_at; }
static u32 gpon_rd(unsigned reg)
{ CHECK(!(reg & 3) && reg / 4 < ARRAY_SIZE(regs)); return regs[reg / 4]; }
static void gpon_wr(unsigned reg, u32 value)
{
    if(reg>=GPON_GTC_DS_TRAFFIC_CFG && reg<GPON_GTC_DS_TRAFFIC_CFG+128*DS_TRAFFIC_CFG_STRIDE)
        CHECK(!lookup_open);
    bool hit = fault();
    CHECK(!(reg & 3) && reg / 4 < ARRAY_SIZE(regs));
    if (!hit || fault_mode == 2) regs[reg / 4] = value;
    writes++;
}
static void gpon_field(unsigned reg, unsigned hi, unsigned lo, u32 value)
{
    u32 mask = (~0u >> (31 - hi)) & (~0u << lo);
    gpon_wr(reg, (gpon_rd(reg) & ~mask) | ((value << lo) & mask));
}
static int luna_port_cam_write(u8 flow, u16 port)
{
    CHECK(!lookup_open);
    bool hit = fault();
    CHECK(flow < 128 && port < 4096);
    if (!hit || fault_mode == 2) cam[flow] = BIT(16) | port;
    writes++;
    return hit && fault_mode != 3 ? -ETIMEDOUT : 0;
}
static int gpon_ds_cam_read(u8 flow)
{ CHECK(flow < 128); cam_read_seen[flow]=true; return fault() ? -EIO : (int)cam[flow]; }
static int luna_cam_xact(unsigned which, unsigned op, u8 flow, void *v, void *hit)
{
    bool failed = fault();
    CHECK(which == LUNA_CAM_PORT && op == GPON_GTC_CAM_OP_CLEAN && flow < 128);
    if (!failed || fault_mode == 2) cam[flow] = 0;
    writes++;
    return failed && fault_mode != 3 ? -ETIMEDOUT : 0;
}
bool luna_gpon_data_ready(void);
bool luna_gpon_receive_ready(void);
static bool luna_receive_admitted;
#include "rx_binding_test_boundary.h"
#include "luna_ds_crypto.inc"
static bool hg1_huawei_failed(void) { return false; }
/* The NIC callback and descriptor lifecycle execute in the ingress suite. */
static unsigned rx_retire_calls;
static void luna_nic_retire_completed(u8 flow)
{
    CHECK(flow < 128 && !cam[flow] && cam_read_seen[flow]);
    CHECK(!(gpon_rd(GPON_GTC_DS_TRAFFIC_CFG+flow*DS_TRAFFIC_CFG_STRIDE)&0x1f));
    CHECK(luna_ds_crypto.state[flow]==LUNA_DS_UNUSED ||
          luna_ds_crypto.state[flow]==LUNA_DS_RETIRING);
    struct luna_rx_binding binding;
    CHECK(!rx_snapshot_now(flow,&binding));
    rx_retire_calls++;
}
#include "driver_crypto.inc"

static int tx(void *sh, u8 queue, const u8 *m)
{
    CHECK(queue == PLM_US_QUEUE_URG);
    memcpy(last_tx, m, sizeof(last_tx)); tx_count++; return 0;
}
static void state(void *sh, enum gpon_ostate s) { }
static void below(void *sh) { luna_activation_ready = false; }
static const struct gpon_ploam_ops ops = {
    .ploam_tx = tx, .port_encrypt = luna_op_port_encrypt,
    .set_hw_onu_id = luna_op_set_hw_onu_id,
    .set_hw_state = state, .on_below_o5 = below,
};
static const struct gpon_ploam_cfg cfg = { 0 };
static struct gpon_ploam onu;

static unsigned attr_reg(unsigned flow) { return 0x1400 + 4 * flow; }
static u32 attr(unsigned flow) { return regs[attr_reg(flow) / 4]; }
static void reset(void)
{
    rx_binding_reset();
    luna_loss_held = false;
    luna_receive_admitted = false;
    memset(cam, 0, sizeof(cam)); memset(regs, 0, sizeof(regs));
    memset(&luna_ds_crypto, 0, sizeof(luna_ds_crypto));
    luna_ds_crypto_ready = luna_data_admitted = luna_activation_ready = true;
    memset(&onu, 0, sizeof(onu));
    onu.ops = &ops; onu.cfg = &cfg; onu.onu_id = 7; onu.state = GPON_O5_OPERATION;
    memcpy(onu.sn, "TEST1234", 8);
    steps = fault_at = fault_mode = writes = tx_count = 0;
    gate_calls=0;gate_error=0;lookup_open=true;
    gate_error_once=false;memset(cam_read_seen,0,sizeof(cam_read_seen));
    rx_retire_calls=0;
    cases++;
}
static void notify(u16 port, u8 bits, u8 destination)
{
    u8 m[GPON_PLOAM_DS_LEN] = {
        destination, PLM_DS_ENCRYPT_PORT, bits, port >> 4,
        (u8)((port << 4) | 0xf), 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0,
    };
    unsigned before = tx_count;
    int count = gpon_ploam_ds(&onu, m, sizeof(m), 100);
    if (destination == 7) {
        CHECK(count == 1 && tx_count == before + 1);
        CHECK(last_tx[0] == 7 && last_tx[1] == 9 && last_tx[2] == 8);
        CHECK(last_tx[3] == destination && last_tx[4] == 8);
        CHECK(!memcmp(last_tx + 5, m + 2, 7));
    } else CHECK(count == 0 && tx_count == before);
}

static void wire_and_lifetime(void)
{
    /* Independently cover every 12-bit identity, including port zero, all
     * 128 physical slots and notification before service installation. */
    for (unsigned port = 0; port < 4096; port++) {
        unsigned flow = port % 128;
        reset();
        regs[attr_reg(flow) / 4] = 0xa5a58000;
        notify(port, 3, 7);
        CHECK(luna_ds_encrypted(port) && !writes && luna_gpon_data_ready());
        CHECK(!luna_ds_port_install(flow, port, 2));
        CHECK(cam[flow] == (BIT(16) | port) && attr(flow) == 0xa5a58012);
        CHECK(luna_gpon_data_ready());
        struct luna_rx_binding binding;
        CHECK(rx_snapshot_now(flow,&binding));
        CHECK(binding.gem==port && binding.flow==flow && luna_gpon_rx_validate(&binding));
        /* A normal mode change alters only AES, including reserved bit 3. */
        regs[attr_reg(flow) / 4] |= 0xd;
        notify(port, 2, 7); CHECK(attr(flow) == 0xa5a5800f);
        CHECK(!luna_gpon_rx_validate(&binding));
        notify(port, 3, 7); CHECK(attr(flow) == 0xa5a5801f);
        CHECK(!gpon_ds_cam_clean(flow));
        CHECK(!cam[flow] && attr(flow) == 0xa5a58000);
        CHECK(!rx_snapshot_now(flow,&binding));
        CHECK(luna_ds_encrypted(port) && luna_gpon_data_ready());
        CHECK(!luna_ds_port_install((flow + 1) % 128, port, 4));
        CHECK((attr((flow + 1) % 128) & 31) == 20);
        CHECK(!gpon_ds_cam_clean((flow + 1) % 128));
        CHECK(!luna_ds_port_install(flow, (port + 1) % 4096, 3));
        CHECK((attr(flow) & 31) == 3); /* no old slot's encryption */
    }
    for (unsigned bits = 0; bits < 256; bits++) {
        reset();
        notify(4095, bits, 7);
        CHECK(luna_ds_encrypted(4095) == ((bits & 3) == 3));
        notify(4095, 3, 7); notify(4095, bits, 7);
        CHECK(luna_ds_encrypted(4095) == (!(bits & 2) || (bits & 1)));
        for (unsigned other = 0; other < 256; other++) if (other != 7) {
            notify(0, 3, other); CHECK(!luna_ds_encrypted(0));
        }
    }
    reset();
    u8 short_frame[13] = {7, 8, 3, 0, 0};
    for (unsigned n = 0; n < 13; n++)
        CHECK(!gpon_ploam_ds(&onu, short_frame, n, 0));
    CHECK(!luna_ds_encrypted(0) && !writes && !tx_count);
}

static void shared_and_reset(void)
{
    reset();
    for (unsigned i = 0; i < 128; i++) {
        CHECK(!luna_ds_port_install(i, i % 2 ? 123 : 456, i % 8));
        regs[attr_reg(i) / 4] |= 0xd2340008;
    }
    notify(123, 3, 7);
    for (unsigned i = 0; i < 128; i++)
        CHECK(attr(i) == (0xd2340008u | (i % 8) | (i % 2 ? 16 : 0)));
    /* A temporary popup keeps policy. A service/MIB teardown likewise
     * removes bindings without ending this activation's encryption state. */
    onu.state = GPON_O6_POPUP;
    CHECK(!gpon_ds_cam_clean(127));
    CHECK(!luna_ds_port_install(127, 123, 2) && (attr(127) & 16));
    CHECK(luna_ds_encrypted(123));
    onu.state = GPON_O5_OPERATION;
    u8 deactivate[13] = {7, PLM_DS_DEACTIVATE_ONU};
    CHECK(!gpon_ploam_ds(&onu, deactivate, sizeof(deactivate), 200));
    CHECK(!luna_ds_encrypted(123) && !luna_ds_crypto_ready && !luna_gpon_data_ready());
    CHECK(onu.onu_id == 255 && onu.state == GPON_O2_STANDBY);
    CHECK(!luna_ds_crypto_reconcile() && luna_ds_crypto_ready);
    for (unsigned i = 0; i < 128; i++) CHECK(!(attr(i) & 16));
    CHECK(!luna_gpon_data_ready()); /* crypto success does not activate ONU */
}

static void failure_recovery(void)
{
    for (unsigned mode = 1; mode <= 3; mode++) {
        /* Two operations during a live mode change: CAM read then attr write. */
        for (unsigned step = 1; step <= 2; step++) {
            reset(); CHECK(!luna_ds_port_install(64, 321, 4));
            steps = 0; fault_at = step; fault_mode = mode;
            notify(321, 3, 7); /* an accepted policy is acknowledged once */
            bool completed = step == 2 && mode == 2;
            CHECK(luna_gpon_data_ready() == completed);
            CHECK((luna_ds_crypto.state[64] == LUNA_DS_APPLIED) == completed);
            fault_at = 0;
            CHECK(!luna_ds_crypto_reconcile());
            CHECK(luna_gpon_data_ready() && attr(64) == 20);
        }
        /* CAM write, CAM read and attr write during initial installation. */
        for (unsigned step = 1; step <= 3; step++) {
            reset(); notify(321, 3, 7);
            steps = 0; fault_at = step; fault_mode = mode;
            int rc = luna_ds_port_install(64, 321, 4);
            bool completed = step == 3 && mode == 2;
            CHECK((rc == 0) == completed && luna_gpon_data_ready() == completed);
            CHECK(luna_ds_crypto.port[64] == 321 && luna_ds_crypto.state[64] != LUNA_DS_UNUSED);
            CHECK(luna_ds_port_install(64, 322, 4) == -EBUSY);
            fault_at = 0;
            if (!cam[64]) CHECK(luna_ds_crypto_reconcile() == -ESTALE);
            else { CHECK(!luna_ds_crypto_reconcile()); CHECK(attr(64) == 20); }
            CHECK(!luna_ds_port_install(64, 321, 4));
            CHECK(luna_gpon_data_ready() && attr(64) == 20);
        }
        for (unsigned step = 1; step <= 3; step++) {
            reset(); notify(321, 3, 7); CHECK(!luna_ds_port_install(64, 321, 4));
            steps = 0; fault_at = step; fault_mode = mode;
            int rc = gpon_ds_cam_clean(64);
            bool completed = step == 3 && mode == 2;
            CHECK((rc == 0) == completed && luna_gpon_data_ready() == completed);
            fault_at = 0;
            if (!completed) {
                CHECK(luna_ds_crypto.state[64] == LUNA_DS_RETIRING);
                CHECK(!luna_ds_crypto_reconcile() && !luna_gpon_data_ready());
                CHECK(luna_ds_port_install(64, 321, 4) == -EBUSY);
            }
            CHECK(!gpon_ds_cam_clean(64) && !cam[64] && !attr(64));
            CHECK(luna_ds_crypto.state[64] == LUNA_DS_UNUSED && luna_gpon_data_ready());
        }
    }
    reset(); CHECK(!luna_ds_port_install(64, 321, 4));
    cam[64] = BIT(16) | 999; /* never apply port 321's flag to port 999 */
    unsigned old_writes = writes;
    notify(321, 3, 7);
    CHECK(!luna_gpon_data_ready() && writes == old_writes && attr(64) == 4);
    CHECK(luna_ds_crypto_reconcile() == -ESTALE);
    CHECK(!gpon_ds_cam_clean(64) && luna_gpon_data_ready());

    reset();
    CHECK(luna_ds_port_install(128, 1, 2) == -EINVAL);
    CHECK(luna_ds_port_install(1, 4096, 2) == -EINVAL);
    CHECK(luna_ds_port_install(1, 1, 8) == -EINVAL);
    CHECK(gpon_ds_cam_clean(128) == -EINVAL);
    luna_ds_encrypt_port(4096, true);
    CHECK(!writes && luna_gpon_data_ready());
}

static void receive_bindings(void)
{
    struct luna_rx_binding old, current;

    for(unsigned flow=0;flow<128;flow++) for(unsigned attributes=0;attributes<8;attributes++) {
        reset();
        CHECK(!luna_ds_port_install(flow,flow?4095:0,attributes));
        bool data=(attributes&6)==2; /* Ethernet bit 1, OMCI bit 2 clear. */
        CHECK(rx_snapshot_now(flow,&current)==data);
        if(data) CHECK(current.gem==(flow?4095:0) && luna_gpon_rx_validate(&current));
        luna_ds_port_retiring(flow);
        CHECK(!rx_snapshot_now(flow,&current));
        CHECK(!gpon_ds_cam_clean(flow));
        CHECK(!rx_snapshot_now(flow,&current));
    }
    for(unsigned mode=1;mode<=3;mode++) for(unsigned step=1;step<=2;step++) {
        reset(); CHECK(!luna_ds_port_install(85,0,2));
        CHECK(rx_snapshot_now(85,&old));
        steps=0; fault_at=step; fault_mode=mode;
        notify(0,3,7);
        CHECK(!luna_gpon_rx_validate(&old));
        if(luna_ds_crypto.state[85]!=LUNA_DS_APPLIED)
            CHECK(!rx_snapshot_now(85,&current));
        fault_at=0; CHECK(!luna_ds_crypto_reconcile());
        CHECK(rx_snapshot_now(85,&current) && current.gem==0);
        CHECK(!luna_gpon_rx_validate(&old));
        old=current; luna_ds_crypto_reset();
        CHECK(!rx_snapshot_now(85,&current) && !luna_gpon_rx_validate(&old));
        CHECK(!luna_ds_crypto_reconcile());
        CHECK(rx_snapshot_now(85,&current) && current.gem==0 && current.version!=old.version);
    }
    for(unsigned mode=1;mode<=3;mode++) for(unsigned step=1;step<=3;step++) {
        reset(); CHECK(!luna_ds_port_install(85,4095,3));
        CHECK(rx_snapshot_now(85,&old));
        steps=0; fault_at=step; fault_mode=mode;
        (void)gpon_ds_cam_clean(85);
        CHECK(!luna_gpon_rx_validate(&old) && !rx_snapshot_now(85,&current));
        fault_at=0; CHECK(!gpon_ds_cam_clean(85));
        CHECK(!luna_ds_port_install(85,4095,3));
        CHECK(rx_snapshot_now(85,&current));
        CHECK(current.gem==old.gem && current.version!=old.version && !luna_gpon_rx_validate(&old));
    }
}

static void identity_encoding(void)
{
    u8 password[GPON_PLOAM_PASSWORD_LEN], serial[GPON_SN_BYTES];
    const u8 expected_password[GPON_PLOAM_PASSWORD_LEN] = "89ABCDEF";
    const u8 expected_serial[GPON_SN_BYTES] = {'U', 'S', 'E', 'R', 0x89, 0xab, 0xcd, 0xef};

    /* A hexadecimal-looking short password is still ASCII. The serial's
     * suffix is binary; these two fields must not share a decoder. */
    CHECK(!gpon_ploam_password_parse("89ABCDEF", password));
    CHECK(!memcmp(password, expected_password, sizeof(password)));
    CHECK(!gpon_sn_parse("USER89ABCDEF", serial));
    CHECK(!memcmp(serial, expected_serial, sizeof(serial)));
    CHECK(gpon_sn_parse("USER:89ABCDEF", serial) != 0);
    CHECK(!gpon_ploam_password_parse("\n", password));
    for (unsigned i = 0; i < sizeof(password); i++)
        CHECK(password[i] == 0);
    CHECK(!gpon_ploam_password_parse("38394142434445460000", password));
    CHECK(!memcmp(password, expected_password, sizeof(password)));
}

static void completed_rx_boundary(void)
{
    for(unsigned flow=0;flow<128;flow++) {
        reset();CHECK(!luna_ds_port_install(flow,flow,3));
        CHECK(!gpon_ds_cam_clean(flow) && rx_retire_calls==1);
        CHECK(luna_ds_crypto.state[flow]==LUNA_DS_UNUSED);
    }
    /* No callback before CAM no-hit and checked attribute withdrawal. A
     * failed transaction retains ownership; retry crosses the boundary. */
    for(unsigned mode=1;mode<=3;mode++) for(unsigned step=1;step<=3;step++) {
        reset();CHECK(!luna_ds_port_install(85,4095,3));
        steps=0;fault_at=step;fault_mode=mode;
        int rc=gpon_ds_cam_clean(85);
        CHECK(rx_retire_calls==(unsigned)(rc==0));
        if(rc)CHECK(luna_ds_crypto.state[85]==LUNA_DS_RETIRING);
        fault_at=0;CHECK(!gpon_ds_cam_clean(85));
        CHECK(rx_retire_calls==1+(unsigned)(rc==0));
    }
}

static void number(unsigned n)
{
    char out[16]; unsigned i = sizeof(out) - 1; out[i] = 0;
    do { out[--i] = '0' + n % 10; n /= 10; } while (n);
    puts(out + i);
}
/* Keep the underlying admission unchanged across a temporary optical hold. */
static void loss_hold(void)
{
    reset();
    CHECK(!luna_ds_port_install(85, 321, 2));
    notify(321, 3, 7);
    CHECK(attr(85) & LUNA_DS_AES);
    CHECK(luna_gpon_data_ready() && luna_gpon_receive_ready());
    luna_loss_held = true;
    CHECK(!luna_gpon_data_ready() && !luna_gpon_receive_ready());
    luna_loss_held = false;
    CHECK(luna_gpon_data_ready() && luna_gpon_receive_ready());

    /* The receive-only admission follows a separate branch in the driver. */
    luna_data_admitted = false;
    luna_receive_admitted = true;
    CHECK(!luna_gpon_data_ready() && luna_gpon_receive_ready());
    luna_loss_held = true;
    CHECK(!luna_gpon_data_ready() && !luna_gpon_receive_ready());
    luna_loss_held = false;
    CHECK(!luna_gpon_data_ready() && luna_gpon_receive_ready());
    CHECK(luna_ds_crypto_ready && (attr(85) & LUNA_DS_AES));
}

static void independent_gate(void)
{
    const int errors[]={-EIO,-EAGAIN,-ENODEV};
    for(unsigned i=0;i<ARRAY_SIZE(errors);i++) {
        reset();gate_error=errors[i];
        CHECK(luna_ds_port_install(85,0,3)==errors[i]);
        CHECK(!writes && !cam[85] && !attr(85));
        CHECK(luna_ds_crypto.state[85]==LUNA_DS_UNUSED && luna_ds_crypto_ready);
        unsigned calls=gate_calls;
        CHECK(!luna_ds_crypto_reconcile() && !writes && lookup_open);
        CHECK(gate_calls==calls && !cam_read_seen[85]);
        gate_error=0;CHECK(luna_ds_port_install(85,0,3)==0);
        CHECK(!lookup_open && luna_ds_crypto_ready && luna_ds_crypto.state[85]==LUNA_DS_APPLIED);
        lookup_open=true;gate_error=errors[i];unsigned before=writes;
        notify(0,3,7);
        CHECK(lookup_open && writes==before && !(attr(85)&LUNA_DS_AES));
        CHECK(luna_ds_encrypted(0) && luna_ds_crypto.state[85]==LUNA_DS_PENDING);
        CHECK(!luna_ds_crypto_ready && !luna_gpon_receive_ready());
        gate_error=0;CHECK(!luna_ds_crypto_reconcile());
        CHECK(!lookup_open && luna_ds_crypto_ready && (attr(85)&LUNA_DS_AES));
    }
    reset();unsigned calls=gate_calls;
    notify(4095,3,7);CHECK(gate_calls==calls && !writes && lookup_open);

    /* A routine pre-CAM gate refusal cannot create an invalid INSTALLING
     * entry which aborts another port's pending encryption batch. */
    reset();CHECK(!luna_ds_port_install(90,5,3));lookup_open=true;
    gate_error=-EAGAIN;gate_error_once=true;
    CHECK(luna_ds_port_install(85,0,3)==-EAGAIN);
    CHECK(luna_ds_crypto.state[85]==LUNA_DS_UNUSED);
    memset(cam_read_seen,0,sizeof(cam_read_seen));
    notify(5,3,7);
    CHECK(!cam_read_seen[85] && cam_read_seen[90]);
    CHECK((attr(90)&LUNA_DS_AES) && luna_ds_crypto_ready && !lookup_open);
    CHECK(!luna_ds_port_install(85,0,3));

    /* Before a hardware write is submitted, preserve an existing confirmed
     * identity and receive binding rather than manufacturing uncertainty. */
    reset();CHECK(!luna_ds_port_install(85,0,3));
    struct luna_rx_binding old;CHECK(rx_snapshot_now(85,&old));
    gate_error=-EAGAIN;lookup_open=true;
    CHECK(luna_ds_port_install(85,0,1)==-EAGAIN);
    CHECK(luna_ds_crypto.state[85]==LUNA_DS_APPLIED && attr(85)==3);
    CHECK(luna_gpon_rx_validate(&old) && luna_ds_crypto_ready && lookup_open);
}

int main(void)
{
    loss_hold();
    independent_gate();
    wire_and_lifetime(); shared_and_reset(); failure_recovery(); receive_bindings();
    identity_encoding();
    completed_rx_boundary();
    puts("GPON GEM encryption: PASS; assertions / scenarios:");
    number(checks); number(cases); return 0;
}
