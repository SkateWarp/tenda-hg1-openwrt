/* SPDX-License-Identifier: GPL-2.0-only */
/* Production withdrawal worker and engine gate with modeled work/MMIO.
 * The native interleaving holds the actual adapter's install exclusion. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#ifndef HG1_OFFLOAD_MIPS
#include <pthread.h>
struct lock { pthread_mutex_t value; };
#define LOCK_INIT { PTHREAD_MUTEX_INITIALIZER }
static _Thread_local unsigned spin_depth, table_depth, tc_depth;
static _Thread_local unsigned lookup_depth;
static pthread_barrier_t install_barrier;
static bool pause_at_install;
#else
struct lock { bool held; };
#define LOCK_INIT { false }
static unsigned spin_depth, table_depth, tc_depth;
static unsigned lookup_depth;
#endif
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint8_t u8;
typedef uint16_t u16;
#define BIT(n) (1u << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define IS_ENABLED(x) (x)
#define IS_REACHABLE(x) (x)
#ifdef HG1_OFFLOAD_IPMC
#define CONFIG_BRIDGE 1
#define CONFIG_IP_MROUTE 1
#define CONFIG_BRIDGE_IGMP_SNOOPING 1
#define CONFIG_NET_SWITCHDEV 1
#endif
#define CONFIG_GPON_FLOW_OFFLOAD 1
#define CONFIG_GPON_FLOW_DIAG 0
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define dev_warn(...) ((void)0)
#define dev_warn_ratelimited(...) ((void)0)
#define pr_warn(...) ((void)0)
#define pr_warn_ratelimited(...) ((void)0)
#define pr_err(...) ((void)0)
#define WARN(x, ...) ((void)(x))
#define VLAN_VID_MASK 4095
#define PAGE_SIZE 4096
#define lockdep_assert_held(lock) assert(((lock) == &bosa_lock && bosa_held) || \
                                        ((lock) == &rtl9602c_l34_tc_mutex && tc_depth))
#include "offload_registers.inc"
#include "optical_registers.inc"
#include "wan_vid_identity.inc"
struct work_struct { void (*fn)(struct work_struct *); bool pending; };
struct net_device { int ifindex, net; bool vlan_qos; };
static bool gpon_edge_vlan_has_qos(const struct net_device *dev) { return dev->vlan_qos; }
struct notifier_block { int unused; };
struct in_device { struct net_device *dev; };
struct in_ifaddr { struct in_device *ifa_dev; u32 ifa_local; };
struct netdev_notifier_info { struct net_device *dev; };
enum { NETDEV_UP, NETDEV_CHANGE, NETDEV_DOWN, NETDEV_GOING_DOWN, NETDEV_UNREGISTER,
       NETDEV_CHANGEADDR, NETDEV_CHANGEMTU };
#define NOTIFY_DONE 0
#define dev_net(dev) ((dev)->net)
#define net_eq(a, b) ((a) == (b))
#define netdev_notifier_info_to_dev(p) (((struct netdev_notifier_info *)(p))->dev)
struct netdev_notifier_changeupper_info {
    struct netdev_notifier_info info;
    struct net_device *upper_dev;
};
enum { NETDEV_PRECHANGEUPPER = 32, NETDEV_CHANGEUPPER };

static u32 ntohl(u32 value)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(value);
#else
    return value;
#endif
}
struct gpon_edge {
    u32 wan_ip, lan_ip;
    int wan_ifindex, wan_lower_ifindex, lan_ifindex;
};
struct rtl9602c_l34 {
    bool ready, inhibited, retiring, engine_on, provisioned;
    struct lock lock, lookup_lock;
    void *sw;
    unsigned owners, groups;
    struct gpon_edge edge;
};
struct rtl9602c_eth {
    struct rtl9602c_l34 l34;
    struct work_struct offload_retire_work;
    struct work_struct l34_retire_work;
    struct notifier_block l34_addr_nb, l34_dev_nb;
    struct lock offload_retire_lock;
    bool offload_managed, offload_closed, offload_stopping, terminal;
    int offload_error;
    void *fo, *dev;
    struct net_device *ndev, *wan_ndev;
};
struct luna_offload_ops { int (*quiesce)(void *, bool); void (*resume)(void *); int (*block_atomic)(void *); };
/* Model a capable adapter for the existing withdrawal tests as well as the
 * HG1, whose silicon ingress has not yet been qualified. */
static bool isolated_ingress;
#define hg1_l34_ingress_isolated() isolated_ingress
static struct rtl9602c_eth ep = {
    .l34.lock = LOCK_INIT, .l34.lookup_lock = LOCK_INIT, .offload_retire_lock = LOCK_INIT
};
static struct lock rtl9602c_l34_tc_mutex = LOCK_INIT;
static struct lock bosa_lock = LOCK_INIT;
static struct lock luna_fsm_lock = LOCK_INIT, luna_omci_lock = LOCK_INIT;
static bool bosa_held, fsm_running, luna_driver_ready = true;
static bool luna_nic_reset_pending, luna_stopping;
static unsigned data_suspends, packet_withdrawals;
static void luna_packet_withdraw(void) { packet_withdrawals++; }
static bool luna_activation_ready, luna_data_admitted, luna_receive_admitted, gpon_data_installed;
static bool luna_aes_arm_valid, luna_aes_parked;
static struct { bool queue_dirty; struct { bool installed; } armed; struct { bool seen; } settle; } luna_data;
static struct { bool data_installed; } luna_ploam;
static struct work_struct gpon_cdr_reset_work;
static struct work_struct gpon_optical_work;
static int luna_health_los, laser_tx_dis = 7;
static bool led_pon_registration_only;
static u32 us_cfg, us_proc_mode, pi_us_ctl;
static int laser_tx_pwr = 8, bosa_laser_up, bosa_cal_error, luna_optical_init_error;
static bool gpon_hold, luna_hg1, luna_hg1_optics_ready, laser_off, skip_bosa;
static bool optics_self_managed, force_laser, datapath_rearm;
static struct { bool hold; } luna_ploam_cfg_live;
static struct {
    bool running;
    int error;
    uint64_t initial_power_deadline;
    u32 sample[2], ddmi;
} hg1_opt;
static u32 luna_optic_last[2];
static u8 gpon_sn_bytes[8];
static int gpio_error;
static unsigned optical_writes, gpio_calls, shutdown_waits;
static bool optical_shutdown, test_admin_stop;
static unsigned test_late_event, test_live_alarm;
static bool test_stuck_pbuf, luna_admin_drain_watch, luna_dis_pin_pending;
static int luna_admin_retire_closed;
static u32 luna_loss_levels(void) { return test_live_alarm; }
static unsigned power_off_calls;
static int power_error;
static bool require_power_off, range_program;
struct gpon_range_request {
    bool identity_defined, identity_changed, ranging_now, activation_wanted, laser_wanted;
};
struct gpon_range_action { bool program, quiesce; int result; };
static unsigned cfg, swctrl, register_writes, flushes, group_flushes, schedules, cases;
static unsigned fail_flush, fail_groups;
static bool fail_after, drop_disable, drop_enable, fail_reset;
static unsigned reset_polls, inhibit_at_reset;
static int rtl9602c_offload_block_atomic(void *cookie);
static unsigned wan_row_writes, fail_wan_row;
static bool check_wan_order;
static void verify_vid_wait(void);

static void lock_take(struct lock *l)
{
#ifndef HG1_OFFLOAD_MIPS
    assert(!pthread_mutex_lock(&l->value));
#else
    assert(!l->held); l->held = true;
#endif
}
static void lock_drop(struct lock *l)
{
#ifndef HG1_OFFLOAD_MIPS
    assert(!pthread_mutex_unlock(&l->value));
#else
    assert(l->held); l->held = false;
#endif
}
static void mutex_lock(struct lock *l)
{
    assert(!spin_depth && !lookup_depth);
#ifndef HG1_OFFLOAD_MIPS
    if (l == &rtl9602c_l34_tc_mutex && pause_at_install)
        (void)pthread_barrier_wait(&install_barrier);
#endif
    lock_take(l);
    if (l == &ep.l34.lock) table_depth++;
    if (l == &rtl9602c_l34_tc_mutex) tc_depth++;
    if (l == &bosa_lock) { assert(!bosa_held); bosa_held = true; }
}
static void mutex_unlock(struct lock *l)
{
    if (l == &ep.l34.lock) { assert(table_depth); table_depth--; }
    if (l == &rtl9602c_l34_tc_mutex) { assert(tc_depth); tc_depth--; }
    if (l == &bosa_lock) { assert(bosa_held); bosa_held = false; }
    lock_drop(l);
}
#define spin_lock_irqsave(l, flags) do { (flags) = 0; lock_take(l); spin_depth++; } while (0)
#define spin_unlock_irqrestore(l, flags) do { (void)(flags); assert(spin_depth); spin_depth--; lock_drop(l); } while (0)
static void spin_lock_bh(struct lock *lock)
{
    assert(lock == &luna_fsm_lock && bosa_held && !spin_depth);
    lock_take(lock);
    spin_depth++;
}
static void spin_unlock_bh(struct lock *lock)
{
    assert(lock == &luna_fsm_lock && bosa_held && spin_depth == 1);
    spin_depth--;
    lock_drop(lock);
}
#define raw_spin_lock_irqsave(l, flags) do { \
    assert((l)==&ep.l34.lookup_lock && !lookup_depth); (flags)=0; lock_take(l); lookup_depth++; \
} while(0)
#define raw_spin_unlock_irqrestore(l, flags) do { \
    (void)(flags); assert((l)==&ep.l34.lookup_lock && lookup_depth==1); lookup_depth--; lock_drop(l); \
} while(0)

static void schedule_work(struct work_struct *w)
{
    if (w == &ep.l34_retire_work)
        assert(tc_depth && !table_depth);
    else
        assert(spin_depth);
    w->pending = true;
    schedules++;
}
static void run_work(struct work_struct *w)
{
    unsigned long flags;
    spin_lock_irqsave(&ep.offload_retire_lock, flags);
    bool pending = w->pending;
    w->pending = false;
    spin_unlock_irqrestore(&ep.offload_retire_lock, flags);
    if (pending) w->fn(w);
}
static void flush_work(struct work_struct *w)
{
    assert(!spin_depth);
    verify_vid_wait();
    if (optical_shutdown) {
        /* The blocking wait must follow optical inhibition, even when
         * cleanup fails or the GPIO operation returned an error. */
        assert(gpio_calls && optical_writes + (test_admin_stop && (pi_us_ctl & 1u)) == 6 * gpio_calls);
        if (require_power_off) assert(power_off_calls);
        shutdown_waits++;
    }
    run_work(w);
}
static void cancel_work_sync(struct work_struct *w) { assert(!spin_depth); w->pending = false; }
static void cancel_delayed_work(struct work_struct *w)
{
    assert(bosa_held && w == &gpon_optical_work && !hg1_opt.running);
    w->pending = false;
}
static u32 l34_rd(struct rtl9602c_l34 *l, u32 off)
{
    assert(l == &ep.l34 && (table_depth || (off == L34_GLB_CFG && lookup_depth)));
    if (off == L34_GLB_CFG) return cfg;
    assert(off == L34_SWTCR0); return swctrl;
}
static void l34_wr(struct rtl9602c_l34 *l, u32 off, u32 value)
{
    assert(l == &ep.l34 && (off == L34_GLB_CFG ? lookup_depth : table_depth)); register_writes++;
    if (off == L34_GLB_CFG) {
        if ((value & 1) ? !drop_enable : !drop_disable) cfg = value;
    } else if (off == L34_SWTCR0) swctrl = value;
    else assert(off == L34_CLR);
}
static bool l34_has_owners(struct rtl9602c_l34 *l) { assert(table_depth); return l->owners; }
static int l34_sweep_orphans(struct rtl9602c_l34 *l, unsigned int *swept)
{
    assert(table_depth && !(cfg & BIT(0)));
    assert(!l->owners);
    *swept = 0;
    return 0;
}
static void l34_owner_counts(struct rtl9602c_l34 *l, unsigned int *nu,
                             unsigned int *no, unsigned int *ni)
{
    *nu = l->owners;
    *no = *ni = 0;
}
static int l34_tbl_write(struct rtl9602c_l34 *l, enum l34_tbl tbl, u16 idx,
                         u32 *words, unsigned int count)
{
    assert(l == &ep.l34 && table_depth && !(cfg & BIT(0)));
    assert(tbl <= L34_TBL_ARP && idx < 128 && count && count <= L34_WORDS_NETIF);
    assert(!l->owners && !l->groups);
    for (unsigned int i = 0; i < count; i++)
        assert(!words[i]);
    return ++wan_row_writes == fail_wan_row ? -ETIMEDOUT : 0;
}
#define readl_poll_timeout(addr, value, condition, delay, limit) ({ \
    (value)=0; \
    if(inhibit_at_reset && ++reset_polls==inhibit_at_reset) { \
        int gate=rtl9602c_offload_block_atomic(&ep); assert(!gate || gate==-EAGAIN); \
    } \
    fail_reset ? -ETIMEDOUT : ((condition) ? 0 : -ETIMEDOUT); \
})
/* No service classifier is reserved by this legacy NIC lifecycle fixture. */
static int l34_cf_wan_release(struct rtl9602c_l34 *l) { (void)l; return 0; }
#include "offload_engine.inc"

static int rtl9602c_ipmc_quiesce(struct rtl9602c_eth *e)
{
    if (check_wan_order) {
        assert(tc_depth && e->l34.retiring && !e->l34.provisioned);
        assert(drop_disable || !(cfg & BIT(0)));
    }
    group_flushes++;
    if (!fail_groups || fail_after) e->l34.groups = 0;
    return fail_groups ? -EIO : 0;
}
static int gpon_flow_offload_flush(void *fo)
{
    assert(fo == &ep); flushes++;
    if (check_wan_order) {
        assert(tc_depth && ep.l34.retiring && !ep.l34.provisioned);
        assert(drop_disable || !(cfg & BIT(0)));
    }
    if (!fail_flush || fail_after) ep.l34.owners = 0;
    return fail_flush ? -ETIMEDOUT : 0;
}
#include "offload_session.inc"
#include "hg1_offload_retire.inc"

struct omci_onu { struct omci_identity id; u32 mib_epoch, mib_value_gen; };
static struct omci_onu test_onu;
static struct omci_identity luna_omci_id;
static bool luna_omci_id_set, luna_hg1_identity_staged;
static unsigned optical_config_changes;
static void hg1_optics_config_changed_locked(void) { assert(bosa_held); optical_config_changes++; }
static struct {
    const struct luna_offload_ops *offload;
    void *cookie;
    bool offload_retry, offload_vid_hold;
    struct omci_onu *onu;
} luna_omci = { .offload = &rtl9602c_offload_ops, .cookie = &ep };
static int vid_before_withdrawal = -1;
static unsigned vid_worker_waits;

static void verify_vid_wait(void)
{
    if (luna_omci.offload_vid_hold) {
        assert(bosa_held && fsm_running && !spin_depth);
        vid_worker_waits++;
    }
}

static u16 get_unaligned_be16(const u8 *p) { return (u16)p[0] << 8 | p[1]; }
static bool omci_farend_known(const u8 *val, unsigned len) { (void)val; return !len; }
static bool omci_omcc_baseline(u8 val) { return val == 0x80; }
#include "wan_vid_parser.inc"

struct kernel_param { void *arg; };
struct kernel_param_ops {
    int (*set)(const char *, const struct kernel_param *);
    int (*get)(char *, const struct kernel_param *);
};
static int param_set_charp(const char *val, const struct kernel_param *kp)
{
    assert(!spin_depth);
    *(char **)kp->arg = (char *)val;
    return 0;
}
static int param_get_charp(char *buf, const struct kernel_param *kp)
{
    const char *s = *(char **)kp->arg;
    size_t n = strlen(s);

    memcpy(buf, s, n);
    buf[n++] = '\n';
    buf[n] = 0;
    return n;
}
static int scnprintf(char *buf, size_t size, const char *format, unsigned vid)
{
    char digits[5];
    int n = 0, length;

    assert(!spin_depth && !strcmp(format, "%u\n"));
    do {
        digits[n++] = '0' + vid % 10;
        vid /= 10;
    } while (vid);
    length = n;
    assert(size > (size_t)n + 1);
    while (n)
        *buf++ = digits[--n];
    *buf++ = '\n';
    *buf = 0;
    return length + 1;
}
static bool sysfs_streq(const char *a, const char *b) { return !strcmp(a, b); }
static bool hg1_huawei_available(void) { return false; }
static u32 omci_mib_generation_next(u32 gen) { return gen + 1; }
static void luna_fsm_stop(void) {
    assert(bosa_held); fsm_running = false;
    if (test_late_event == 1) luna_health_los = 1;
    if (test_late_event == 3) test_live_alarm = BIT(1);
}
static void luna_resume_poll(void) { assert(bosa_held); if (!luna_nic_reset_pending) fsm_running = true; }
/* This suite isolates offload shutdown ordering; the complete optical owner
 * and its recovery bookkeeping execute in test_optics_runtime.py. */
static void hg1_optics_recovery_cancel_locked(void) { assert(bosa_held); }
static void hg1_optics_recovery_stopped_locked(int error) { (void)error; assert(bosa_held); }
static void gpon_ploam_set_data_installed(typeof(luna_ploam) *p, bool installed)
{
    if (vid_before_withdrawal >= 0) {
        assert(bosa_held && spin_depth == 1 && fsm_running);
        assert(packet_withdrawals && !luna_data_admitted && !luna_receive_admitted);
        assert(ep.l34.inhibited && !(cfg & BIT(0)));
        assert(get_unaligned_be16(luna_omci_id.wan_vlan) == vid_before_withdrawal);
        assert(get_unaligned_be16(test_onu.id.wan_vlan) == vid_before_withdrawal);
    }
    assert(p == &luna_ploam);
    p->data_installed = installed;
    data_suspends++;
}
static void gpon_wr(unsigned reg, unsigned value)
{
    assert(bosa_held && !fsm_running && !luna_activation_ready && !luna_data_admitted);
    if (reg == GPON_GTC_US_CFG) { assert(value == GPON_US_CFG_BEN_POLAR); us_cfg = value; }
    else if (reg == GPON_GTC_US_WRITE_PROTECT)
        assert(value == GPON_US_WP_UNLOCK || value == GPON_US_WP_LOCK);
    else assert((reg == GPON_GTC_US_PLOAM_CFG || reg == GPON_GTC_US_PLOAM_IND) && !value);
    optical_writes++;
}
static void gpon_wr_us_protected(unsigned reg, unsigned value) { gpon_wr(reg, value); }
static void gpon_field(unsigned reg, unsigned hi, unsigned lo, unsigned value)
{
    assert(reg == GPON_GTC_US_PROC_MODE && !hi && !lo && !value);
    us_proc_mode &= ~BIT(0);
}
static void pi_field(unsigned reg, unsigned hi, unsigned lo, unsigned value)
{
    assert(reg == PI_PONIP_CTL_US && !hi && !lo && !value);
    if (!test_stuck_pbuf) pi_us_ctl &= ~BIT(0);
    optical_writes++;
}
static u32 gpon_rd(unsigned reg)
{
    assert(reg == GPON_GTC_US_CFG || reg == GPON_GTC_US_PROC_MODE);
    return reg == GPON_GTC_US_CFG ? us_cfg : us_proc_mode;
}
static u32 pi_rd(unsigned reg)
{
    assert(reg == PI_PONIP_CTL_US);
    return pi_us_ctl;
}
static void gpon_led_pon_set(u8 state) { assert(gpio_calls && state == 1); }
static void gpon_led_los_set(bool los) { assert(gpio_calls && !los); }
static int luna_gpio_drive(int gpio, bool inhibit, const char *why)
{
    /* Failed activation tests must never reach either release operation. */
    assert(inhibit && why && !fsm_running);
    assert(!luna_data_admitted && !luna_data.armed.installed && !gpon_data_installed);
    assert(ep.l34.inhibited || !ep.offload_managed || !luna_omci.offload);
    if (gpio == laser_tx_pwr) { power_off_calls++; return power_error; }
    assert(gpio == laser_tx_dis);
    gpio_calls++;
    return gpio_error;
}
static bool gpon_sn_is_set(const u8 *sn) { (void)sn; return true; }
static void gpon_range_plan(const struct gpon_range_request *r, struct gpon_range_action *a)
{ (void)r; a->program = range_program; a->quiesce = true; a->result = 0; }
static bool bosa_regs_live(void) { return true; }
static int luna_gn_calibrate_locked(void) { assert(false); return -EIO; }
static void gpon_apply_identity_change(void) { assert(false); }
static void gpon_send_cpu_ploam(unsigned q, const u8 *message)
{ (void)q; (void)message; assert(false); }
static void gpon_us_feed_rearm(void) { assert(false); }
/* This fixture isolates the offload half of reset. */
static void hg1_huawei_nic_reset_begin(void) {}
static void hg1_huawei_nic_reset_end(void) {}
static int hg1_huawei_quiesce(void) {
    if (test_late_event == 2) luna_nic_reset_pending = true;
    if (test_late_event == 4) test_live_alarm = BIT(0);
    return 0;
}
static inline void gpon_set_us_start(bool enable)
{
    gpon_wr(GPON_GTC_US_WRITE_PROTECT, GPON_US_WP_UNLOCK);
    gpon_field(GPON_GTC_US_PROC_MODE, 0, 0, enable);
    gpon_wr(GPON_GTC_US_WRITE_PROTECT, GPON_US_WP_LOCK);
}

#define LUNA_FS_LOFF BIT(14)
static inline void luna_pbuf_field(unsigned bit, unsigned value)
{
    pi_field(PI_PONIP_CTL_US, bit, bit, value);
}
static inline void luna_loss_forget_pending(void) {}

static bool luna_dis_inhibit, luna_loss_fault;
static inline int luna_dis_rx_only_locked(void) { assert(false); return -EIO; }
static inline int luna_dis_release_pin(void)
{
    return luna_gpio_drive(laser_tx_dis, false, "TX_DISABLE release");
}
#define GPON_O5_OPERATION 5
#define SOC_IO_GPIO_EN 0x48
#define SOC_IO_MODE_EN 0x23018
static int gpon_fsm_state;
static bool luna_loss_held, test_geometry, test_bad_mux;
static unsigned test_retires, test_retire_fault;
static struct { const char *phase, *wait; int error; } luna_admin_retire;
static bool luna_data_queue_geometry_ok(void) { return test_geometry; }
static u32 sw_rd(unsigned reg)
{
    if (reg == SOC_IO_GPIO_EN)
        return test_bad_mux ? 0 : BIT(0) | BIT(13);
    assert(reg == SOC_IO_MODE_EN);
    return 0x01024040;
}
static int luna_data_retire_stage(const char **phase, const char **wait)
{
    assert(bosa_held && !fsm_running && !luna_activation_ready);
    assert(gpio_calls && power_off_calls && !gpio_error && !power_error);
    assert(!us_proc_mode && us_cfg == GPON_US_CFG_BEN_POLAR && (pi_us_ctl & 1));
    assert(shutdown_waits && ep.offload_closed && luna_data.queue_dirty && test_geometry);
    test_retires++;
    if (test_retire_fault) {
        *phase = "queue-drain-data";
        *wait = test_retire_fault == 1 ? "pre-submit" : "post-submit";
        return -ETIMEDOUT;
    }
    luna_data.queue_dirty = false;
    return 0;
}
/* The leased case runs the same quiesce code in test_upstream_lease.c. */
static bool luna_lease_read(void *out) { (void)out; return false; }
static u64 luna_lease_revoke(void *cookie) { (void)cookie; return 0; }
static void luna_lease_ack(void *cookie, u64 version) { (void)cookie; assert(!version); }
#include "offload_reset.inc"
#include "wan_vid_param.inc"

static void reset(void)
{
    assert(!spin_depth && !lookup_depth && !table_depth && !tc_depth && !bosa_held);
    assert(!luna_omci.offload_vid_hold);
    reset_polls=inhibit_at_reset=0;
    fsm_running = true; data_suspends = packet_withdrawals = 0; luna_omci.offload_retry = false;
    luna_driver_ready = luna_activation_ready = luna_data_admitted = true;
    luna_aes_arm_valid=luna_aes_parked=true;
    luna_receive_admitted = true;
    luna_nic_reset_pending = false;
    gpon_data_installed = luna_data.armed.installed = luna_ploam.data_installed = true;
    luna_data.settle.seen = true;
    luna_health_los = 0;
    luna_omci.offload = &rtl9602c_offload_ops;
    gpio_error = 0; optical_writes = gpio_calls = shutdown_waits = 0;
    optical_shutdown = false;
    power_off_calls = 0; power_error = 0; require_power_off = false;
    bosa_laser_up = 1; bosa_cal_error = luna_optical_init_error = 0;
    gpon_hold = laser_off = skip_bosa = false;
    luna_hg1 = luna_hg1_optics_ready = true;
    luna_hg1_identity_staged = true;
    optical_config_changes = 0;
    vid_before_withdrawal = -1;
    vid_worker_waits = 0;
    omci_id_default(&luna_omci_id);
    assert(omci_id_set_str(&luna_omci_id, OMCI_ID_WAN_VLAN, "20"));
    luna_omci_id_set = true;
    test_onu = (struct omci_onu) { .id = luna_omci_id, .mib_epoch = 17, .mib_value_gen = 23 };
    luna_omci.onu = &test_onu;
    led_pon_registration_only = true;
    us_cfg = GPON_US_CFG_VAL; us_proc_mode = pi_us_ctl = BIT(0);
    optics_self_managed = force_laser = datapath_rearm = false;
    memset(&hg1_opt, 0, sizeof(hg1_opt)); hg1_opt.running = true;
    luna_ploam_cfg_live.hold = false; range_program = true;
    ep.l34.ready = ep.l34.engine_on = ep.l34.provisioned = true;
    ep.l34.inhibited = ep.l34.retiring = false;
    ep.l34.owners = 2; ep.l34.groups = 3;
    ep.offload_managed = true;
    isolated_ingress = true;
    ep.offload_closed = ep.offload_stopping = false;
    ep.offload_error = 0;
    ep.fo = &ep;
    ep.offload_retire_work.fn = rtl9602c_offload_retire_work;
    ep.offload_retire_work.pending = false;
    ep.l34_retire_work.fn = rtl9602c_l34_retire_work;
    ep.l34_retire_work.pending = false;
    cfg = 0xf00d0101; swctrl = 0xe0000000;
    register_writes = flushes = group_flushes = schedules = 0;
    fail_flush = fail_groups = 0;
    wan_row_writes = fail_wan_row = 0;
    check_wan_order = false;
    fail_after = drop_disable = drop_enable = fail_reset = false;
}

static void admin_stop(void)
{
    for (unsigned scenario = 0; scenario < 26; scenario++) {
        reset();
        test_admin_stop = optical_shutdown = require_power_off = true;
        test_retires = test_retire_fault = test_late_event = 0;
        luna_loss_held = luna_loss_fault = luna_dis_inhibit = test_bad_mux = false;
        luna_data.queue_dirty = test_geometry = true;
        gpon_fsm_state = GPON_O5_OPERATION;
        switch (scenario) {
        case 2: luna_loss_held = true; break;
        case 3: luna_loss_fault = true; break;
        case 4: luna_dis_inhibit = true; break;
        case 5: luna_stopping = true; break;
        case 6: luna_nic_reset_pending = true; break;
        case 7: luna_health_los = 1; break;
        case 8: gpon_fsm_state = 2; break;
        case 9: luna_data.queue_dirty = false; break;
        case 10: test_geometry = false; break;
        case 11: pi_us_ctl = 0; break;
        case 12: gpio_error = -EIO; break;
        case 13: power_error = -EACCES; break;
        case 14: test_bad_mux = true; break;
        case 15: fail_flush = 1; break;
        case 16: test_retire_fault = 1; break;
        case 17: test_retire_fault = 2; break;
        case 18: luna_hg1_optics_ready = false; break;
        case 19: test_late_event = 1; break;
        case 20: test_late_event = 2; break;
        case 21: test_late_event = 3; break;
        case 22: test_late_event = 4; break;
        case 23: luna_dis_pin_pending = true; break;
        case 24: test_stuck_pbuf = true; break;
        case 25: test_stuck_pbuf = true; test_retire_fault = 2; break;
        }
        mutex_lock(&bosa_lock);
        int rc = scenario == 1 ? hg1_optics_stop_locked(-EIO) :
                                 hg1_optics_stop_mode_locked(0, true);
        mutex_unlock(&bosa_lock);
        assert(gpio_calls == 1 && power_off_calls == 1 && shutdown_waits == 1);
        assert(!!pi_us_ctl == test_stuck_pbuf && !us_proc_mode && us_cfg == GPON_US_CFG_BEN_POLAR);
        assert(!luna_admin_drain_watch);
        assert(!luna_activation_ready && !fsm_running && !hg1_opt.running);
        assert(test_retires == (scenario == 0 || scenario == 16 || scenario == 17 || scenario >= 24));
        assert(luna_data.queue_dirty == (scenario != 0 && scenario != 9 && scenario != 24));
        if (scenario == 0)
            assert(!rc && !strcmp(luna_admin_retire.phase, "retired"));
        if (scenario == 16 || scenario == 17) {
            assert(rc == -ETIMEDOUT && luna_admin_retire.error == rc);
            assert(!strcmp(luna_admin_retire.phase, "queue-drain-data"));
            assert(!strcmp(luna_admin_retire.wait, scenario == 16 ? "pre-submit" : "post-submit"));
        }
        if (scenario == 24 || scenario == 25) {
            assert(!luna_admin_retire_closed);
            assert(rc == (scenario == 24 ? -EIO : -ETIMEDOUT));
            assert(!strcmp(luna_admin_retire.phase, scenario == 24 ? "pbuf-close" : "queue-drain-data"));
            assert(scenario == 24 ? !luna_admin_retire.wait : !strcmp(luna_admin_retire.wait, "post-submit"));
        }
        if (scenario == 0 || scenario == 16 || scenario == 17) assert(luna_admin_retire_closed == 1);
        if (scenario >= 12 && scenario <= 15)
            assert(rc < 0 && !test_retires);
        luna_stopping = luna_nic_reset_pending = luna_loss_held = luna_loss_fault = luna_dis_inhibit = false;
        test_admin_stop = test_stuck_pbuf = luna_dis_pin_pending = false;
        test_late_event = test_live_alarm = 0;
        cases++;
    }
}

static void optical_stop(void)
{
    /* Suspend can run from the timer without taking any sleeping lock. */
    reset(); luna_data_suspend();
    assert(fsm_running && !luna_data_admitted && !luna_data.armed.installed);
    assert(ep.l34.inhibited && !ep.offload_closed && !flushes && !gpio_calls);
    run_work(&ep.offload_retire_work);
    assert(ep.offload_closed && !ep.l34.owners); cases++;

    for (unsigned failure = 0; failure < 4; failure++) {
        reset(); optical_shutdown = true;
        if (failure & 1) gpio_error = -EIO;
        if (failure & 2) fail_flush = 1;
        mutex_lock(&bosa_lock);
        int rc = luna_quiesce_locked();
        assert(rc == ((failure & 1) ? -EIO : (failure & 2) ? -ETIMEDOUT : 0));
        assert(!luna_activation_ready && !fsm_running && luna_health_los == -1);
        assert(!luna_aes_arm_valid && !luna_aes_parked);
        assert(!luna_data_admitted && !luna_data.armed.installed && !gpon_data_installed);
        assert(ep.l34.inhibited && gpio_calls == 1 && shutdown_waits == 1);
        assert(ep.offload_closed == !(failure & 2));
        assert(ep.l34.owners == ((failure & 2) ? 2u : 0u));
        /* No timer restart is needed for explicit process-context retry. */
        fail_flush = 0; gpio_error = 0;
        assert(!luna_quiesce_locked());
        assert(ep.offload_closed && !ep.l34.owners && !fsm_running);
        mutex_unlock(&bosa_lock);
        cases++;
    }
    reset(); luna_omci.offload = NULL;
    mutex_lock(&bosa_lock);
    assert(!luna_quiesce_locked());
    assert(!luna_activation_ready && !fsm_running && gpio_calls == 1 && !flushes);
    mutex_unlock(&bosa_lock); cases++;

    /* HG1 shutdown must attempt independent power-off before table waits,
     * even after failed inhibition. Preserve the first meaningful error. */
    for (unsigned failure = 0; failure < 10; failure++) {
        reset(); optical_shutdown = require_power_off = true;
        if (failure & 1) gpio_error = -EIO;
        if (failure & 2) power_error = -EACCES;
        if (failure & 4) fail_flush = 1;
        if (failure == 9) hg1_opt.error = -ENOSPC;
        hg1_opt.ddmi = 1;
        int cause = failure == 8 ? -ERANGE : 0;
        int expected = failure == 9 ? -ENOSPC : cause ? cause :
            gpio_error ? gpio_error : power_error ? power_error : fail_flush ? -ETIMEDOUT : 0;
        gpon_optical_work.pending = true;
        mutex_lock(&bosa_lock);
        hg1_optics_stop_locked(cause);
        assert(!hg1_opt.ddmi);
        assert(!gpon_optical_work.pending);
        assert(!hg1_opt.running && !luna_hg1_optics_ready && !bosa_laser_up);
        assert(gpon_hold && laser_off && skip_bosa && luna_ploam_cfg_live.hold);
        assert(power_off_calls == 1 && gpio_calls == 1 && shutdown_waits == 1);
        assert(hg1_opt.error == expected && bosa_cal_error == expected && luna_optical_init_error == expected);
        assert(!luna_activation_ready && !fsm_running && ep.l34.inhibited);
        mutex_unlock(&bosa_lock); cases++;
    }
    for (unsigned program = 0; program < 2; program++) {
        reset(); optical_shutdown = true; fail_flush = 1; range_program = program;
        mutex_lock(&bosa_lock);
        assert(luna_activate_locked(true) == -ETIMEDOUT);
        assert(!luna_activation_ready && !fsm_running && !ep.offload_closed);
        assert(ep.l34.inhibited && ep.l34.owners == 2 && !power_off_calls);
        assert(gpio_calls == program + 1 && shutdown_waits == program + 1);
        mutex_unlock(&bosa_lock); cases++;
    }
}

static void nic_reset(void)
{
    reset();
    assert(!luna_gpon_nic_reset_begin());
    assert(bosa_held && !fsm_running && data_suspends == 1);
    assert(ep.offload_closed && ep.l34.inhibited && !(cfg & 1));
    unsigned before = flushes;
    /* The hardware reset invalidates the earlier acknowledgement. */
    cfg |= 1; ep.l34.engine_on = true;
    luna_gpon_nic_reset_end();
    assert(!bosa_held && fsm_running && ep.offload_closed);
    assert(ep.l34.inhibited && !(cfg & 1) && flushes == before + 1);
    cases++;

    reset();
    assert(!luna_gpon_nic_reset_begin());
    cfg |= 1; ep.l34.engine_on = true; drop_disable = true;
    luna_gpon_nic_reset_end();
    assert(!bosa_held && fsm_running && !ep.offload_closed);
    assert(luna_data_offload_quiesce(false) == -EIO);
    rtl9602c_offload_resume(&ep);
    assert(ep.l34.inhibited && (cfg & 1));
    drop_disable = false;
    run_work(&ep.offload_retire_work);
    assert(!luna_data_offload_quiesce(false) && !(cfg & 1));
    cases++;

    reset(); fail_flush = 1;
    assert(luna_gpon_nic_reset_begin() == -ETIMEDOUT);
    assert(!bosa_held && fsm_running && data_suspends == 1);
    assert(ep.l34.inhibited && !ep.offload_closed && ep.l34.owners == 2);
    fail_flush = 0;
    assert(!luna_gpon_nic_reset_begin());
    luna_gpon_nic_reset_end();
    assert(!bosa_held && ep.offload_closed && !ep.l34.owners);
    cases++;

    reset();
    assert(!luna_gpon_nic_reset_begin());
    luna_gpon_nic_reset_abort();
    assert(!bosa_held && luna_nic_reset_pending && !fsm_running);
    assert(!luna_data_admitted && !luna_receive_admitted && ep.offload_closed);
    fail_flush = 1;
    /* A new failed withdrawal must not undo the unresolved MAC pause. */
    assert(luna_gpon_nic_reset_begin() == -ETIMEDOUT);
    assert(!bosa_held && luna_nic_reset_pending && !fsm_running);
    fail_flush = 0;
    mutex_lock(&bosa_lock);
    assert(luna_activate_locked(true) == -EBUSY);
    assert(!gpio_calls && !power_off_calls && !optical_writes);
    mutex_unlock(&bosa_lock);
    assert(!luna_gpon_nic_reset_begin());
    luna_gpon_nic_reset_end();
    assert(!bosa_held && !luna_nic_reset_pending && fsm_running && ep.offload_closed);
    cases++;
}

static void lifecycle(void)
{
    reset();
    assert(rtl9602c_offload_ops.quiesce(&ep, false) == -EAGAIN);
    assert(ep.l34.inhibited && !ep.offload_closed && !(cfg & BIT(0)));
    assert(!ep.l34.engine_on && ep.l34.owners == 2 && ep.l34.groups == 3);
    rtl9602c_offload_ops.resume(&ep);
    assert(ep.l34.inhibited); /* A pending close cannot be reopened. */
    run_work(&ep.offload_retire_work);
    assert(ep.offload_closed && !ep.l34.engine_on && !ep.l34.provisioned);
    assert(!ep.l34.owners && !ep.l34.groups && cfg == 0xf00d0100);
    unsigned before = schedules;
    assert(!rtl9602c_offload_ops.quiesce(&ep, false) && schedules == before);
    rtl9602c_offload_ops.resume(&ep);
    assert(!ep.l34.inhibited && !ep.offload_closed && !(cfg & 1));
    ep.l34.owners = 5;
    assert(!rtl9602c_offload_ops.quiesce(&ep, true));
    assert(ep.offload_closed && !ep.l34.owners);
    cases++;

    reset(); ep.l34.inhibited = true; ep.offload_error = -EAGAIN;
    rtl9602c_offload_resume(&ep);
    assert(ep.l34.inhibited && ep.offload_retire_work.pending);
    run_work(&ep.offload_retire_work); rtl9602c_offload_resume(&ep);
    assert(!ep.l34.inhibited && !ep.l34.owners); cases++;

    reset(); ep.l34.ready = false; ep.l34.inhibited = true;
    assert(!rtl9602c_offload_quiesce(&ep, true));
    assert(ep.offload_closed && !register_writes && !flushes && !group_flushes); cases++;

    reset(); ep.offload_managed = false;
    assert(!rtl9602c_offload_quiesce(&ep, true));
    rtl9602c_offload_resume(&ep);
    assert(!ep.l34.inhibited && !register_writes && !schedules); cases++;

    reset(); rtl9602c_offload_retire_stop(&ep);
    assert(ep.offload_stopping && ep.offload_closed && ep.l34.inhibited);
    assert(rtl9602c_offload_quiesce(&ep, false) == -ENODEV);
    rtl9602c_offload_resume(&ep); assert(ep.l34.inhibited);
    assert(!ep.offload_retire_work.pending); cases++;
}

static void faults(void)
{
    for (unsigned stage = 0; stage < 3; stage++) for (unsigned after = 0; after < 2; after++) {
        reset(); fail_after = after;
        if (stage == 0) fail_groups = 1;
        if (stage == 1) fail_flush = 1;
        if (stage == 2) drop_disable = true;
        int rc = rtl9602c_offload_quiesce(&ep, true);
        assert(rc == (stage == 1 ? -ETIMEDOUT : -EIO));
        assert(!ep.offload_closed && ep.l34.inhibited);
        if (stage != 2) assert(!(cfg & 1) && !ep.l34.engine_on);
        for (unsigned retry = 0; retry < 3; retry++) {
            rtl9602c_offload_resume(&ep);
            assert(ep.l34.inhibited);
            assert(rtl9602c_offload_quiesce(&ep, true) == rc);
        }
        fail_groups = fail_flush = 0; drop_disable = false;
        assert(!rtl9602c_offload_quiesce(&ep, true));
        assert(ep.offload_closed && !ep.l34.owners && !ep.l34.groups && !(cfg & 1));
        cases++;
    }
    reset(); ep.l34.inhibited = true;
    mutex_lock(&ep.l34.lock);
    unsigned before = register_writes;
    assert(l34_engine_on(&ep.l34) == -EAGAIN && register_writes == before);
    mutex_unlock(&ep.l34.lock);
    assert(rtl9602c_l34_quiesce(&ep.l34) == -EBUSY);
    assert(!ep.l34.engine_on && ep.l34.owners == 2 && !(cfg & 1));
    ep.l34.owners = 0;
    assert(!rtl9602c_l34_quiesce(&ep.l34));
    ep.l34.inhibited = false;
    mutex_lock(&ep.l34.lock);
    drop_enable = true;
    assert(l34_engine_on(&ep.l34) == -EIO && !ep.l34.engine_on);
    drop_enable = false; fail_reset = true;
    assert(l34_engine_on(&ep.l34) == -ETIMEDOUT && !ep.l34.engine_on);
    fail_reset = false;
    assert(!l34_engine_on(&ep.l34) && ep.l34.engine_on && (cfg & 1));
    mutex_unlock(&ep.l34.lock); cases++;
}

static struct net_device lan_port = { .ifindex = 2, .net = 1 };
static struct net_device wan_port = { .ifindex = 3, .net = 1 };
static struct net_device wan_vlan = { .ifindex = 4, .net = 1 };
static struct net_device ppp_port = { .ifindex = 5, .net = 1 };
static struct net_device lan_bridge = { .ifindex = 6, .net = 1 };
static struct net_device other_port = { .ifindex = 7, .net = 1 };
static struct net_device other_net_ppp = { .ifindex = 5, .net = 2 };

static void wan_fixture(void)
{
    reset();
    ep.ndev = &lan_port;
    ep.wan_ndev = &wan_port;
    ep.l34.edge = (struct gpon_edge) {
        .wan_ip = 0xc633642a, .lan_ip = 0xc0000201,
        .wan_ifindex = ppp_port.ifindex, .wan_lower_ifindex = wan_vlan.ifindex,
        .lan_ifindex = lan_bridge.ifindex,
    };
    check_wan_order = true;
}

static void netdev_event(struct net_device *device, unsigned long event)
{
    struct netdev_notifier_info info = { .dev = device };

    assert(rtl9602c_l34_netdev_event(&ep.l34_dev_nb, event, &info) == NOTIFY_DONE);
}

static void addr_removed(struct net_device *device, u32 ip)
{
    struct in_device in = { .dev = device };
    struct in_ifaddr addr = { .ifa_dev = &in, .ifa_local = ntohl(ip) };

    assert(rtl9602c_l34_inetaddr_event(&ep.l34_addr_nb, NETDEV_DOWN, &addr) == NOTIFY_DONE);
}

static void assert_closed_before_work(void)
{
    assert(ep.l34_retire_work.pending && ep.l34.retiring && !ep.l34.provisioned);
    assert(!ep.l34.engine_on && !(cfg & BIT(0)));
    assert(ep.l34.owners == 2 && ep.l34.groups == 3);
    assert(!flushes && !group_flushes && !wan_row_writes);
}

static void wan_events(void)
{
    for (unsigned int event = NETDEV_PRECHANGEUPPER; event <= NETDEV_CHANGEUPPER; event++) {
        struct netdev_notifier_changeupper_info info = {
            .info.dev = &other_port, .upper_dev = &lan_bridge,
        };
        wan_fixture();
        rtl9602c_l34_netdev_event(&ep.l34_dev_nb, event, &info);
        assert_closed_before_work();
        cases++;
    }
    wan_fixture();
    addr_removed(&other_port, ep.l34.edge.wan_ip);
    addr_removed(&other_net_ppp, ep.l34.edge.wan_ip);
    addr_removed(&ppp_port, ep.l34.edge.lan_ip);
    netdev_event(&other_net_ppp, NETDEV_DOWN);
    netdev_event(&ppp_port, NETDEV_GOING_DOWN);
    assert(ep.l34.provisioned && (cfg & BIT(0)) && !schedules);
    netdev_event(&ppp_port, NETDEV_DOWN);
    assert_closed_before_work();
    run_work(&ep.l34_retire_work);
    assert(!ep.l34.retiring && !ep.l34.owners && !ep.l34.groups);
    assert(wan_row_writes == 8 && !(cfg & BIT(0)));
    cases++;

    wan_fixture();
    addr_removed(&lan_bridge, ep.l34.edge.lan_ip);
    assert_closed_before_work();
    cases++;

    wan_fixture();
    netdev_event(&wan_vlan, NETDEV_CHANGE);
    other_port.vlan_qos = true;
    netdev_event(&other_port, NETDEV_CHANGE);
    assert(ep.l34.provisioned && (cfg & BIT(0)) && !schedules);
    wan_vlan.vlan_qos = true;
    netdev_event(&wan_vlan, NETDEV_CHANGE);
    assert_closed_before_work();
    wan_vlan.vlan_qos = other_port.vlan_qos = false;
    cases++;

    const struct { struct net_device *dev; unsigned event; } changes[] = {
        { &wan_vlan, NETDEV_UNREGISTER }, { &wan_vlan, NETDEV_CHANGEADDR },
        { &ppp_port, NETDEV_CHANGEMTU }, { &lan_port, NETDEV_DOWN },
        { &wan_port, NETDEV_DOWN }, { &lan_bridge, NETDEV_DOWN },
    };
    for (unsigned int i = 0; i < ARRAY_SIZE(changes); i++) {
        wan_fixture();
        netdev_event(changes[i].dev, changes[i].event);
        assert_closed_before_work();
        cases++;
    }
}

static void wan_cleanup_faults(void)
{
    for (unsigned int failure = 0; failure < 11; failure++) {
        wan_fixture();
        if (failure == 0)
            drop_disable = true;
        else if (failure == 1)
            fail_flush = 1;
        else if (failure == 2)
            fail_groups = 1;
        else
            fail_wan_row = failure - 2;

        addr_removed(&ppp_port, ep.l34.edge.wan_ip);
        assert(ep.l34_retire_work.pending && !ep.l34.provisioned && ep.l34.retiring);
        assert(ep.l34.engine_on == drop_disable && !!(cfg & BIT(0)) == drop_disable);
        run_work(&ep.l34_retire_work);
        assert(ep.l34.retiring && !ep.l34.provisioned);
        if (failure < 3)
            assert(!wan_row_writes);
        else
            assert(wan_row_writes == fail_wan_row);

        mutex_lock(&ep.l34.lock);
        unsigned int before = register_writes;
        assert(l34_engine_on(&ep.l34) == -EAGAIN && register_writes == before);
        mutex_unlock(&ep.l34.lock);

        /* A later install can finish the previous cleanup under the TC lock. */
        drop_disable = false;
        fail_flush = fail_groups = fail_wan_row = 0;
        wan_row_writes = 0;
        mutex_lock(&rtl9602c_l34_tc_mutex);
        assert(!rtl9602c_l34_retire_edge(&ep));
        mutex_unlock(&rtl9602c_l34_tc_mutex);
        assert(!ep.l34.retiring && !ep.l34.owners && !ep.l34.groups);
        assert(!ep.l34.provisioned && !(cfg & BIT(0)) && wan_row_writes == 8);
        cases++;
    }
}

#ifndef HG1_OFFLOAD_MIPS
static void *worker_thread(void *unused)
{
    (void)unused; run_work(&ep.offload_retire_work); return NULL;
}
static void install_interleaving(void)
{
    reset();
    mutex_lock(&rtl9602c_l34_tc_mutex);
    assert(!pthread_barrier_init(&install_barrier, NULL, 2));
    assert(rtl9602c_offload_quiesce(&ep, false) == -EAGAIN);
    pause_at_install = true;
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, worker_thread, NULL));
    (void)pthread_barrier_wait(&install_barrier);
    /* The already-running install finishes before the worker can flush it. */
    assert(!ep.offload_closed && ep.l34.inhibited && !flushes);
    ep.l34.owners = 7;
    mutex_unlock(&rtl9602c_l34_tc_mutex);
    assert(!pthread_join(thread, NULL));
    pause_at_install = false;
    assert(!pthread_barrier_destroy(&install_barrier));
    assert(ep.offload_closed && !ep.l34.owners && !(cfg & 1));
    cases++;
}
#endif
static void crypto_gate(void)
{
    reset(); cfg=0xa5a50001u;
#ifdef HG1_OFFLOAD_IPMC
    assert(luna_data_offload_block()==-EAGAIN);
#else
    assert(!luna_data_offload_block());
#endif
    assert(ep.l34.inhibited && !ep.offload_closed && !ep.l34.engine_on);
    assert(cfg==0xa5a50000u && luna_omci.offload_retry);
    assert(ep.l34.owners==2 && ep.l34.groups==3 && !flushes && !group_flushes);
    rtl9602c_offload_resume(&ep); assert(ep.l34.inhibited && !(cfg&1));
    run_work(&ep.offload_retire_work);
    assert(ep.offload_closed && !ep.l34.owners && !ep.l34.groups);
    rtl9602c_offload_resume(&ep);
    assert(!ep.l34.inhibited && !ep.l34.engine_on && !(cfg&1));cases++;

    reset();drop_disable=true;
    assert(luna_data_offload_block()==-EIO);
    assert(ep.l34.inhibited && ep.l34.engine_on && (cfg&1) && !ep.offload_closed);
    assert(ep.l34.owners==2 && ep.offload_retire_work.pending);
    run_work(&ep.offload_retire_work);assert(!ep.offload_closed);
    drop_disable=false;
#ifdef HG1_OFFLOAD_IPMC
    assert(luna_data_offload_block()==-EIO); /* prior cleanup remains unacknowledged */
#else
    assert(!luna_data_offload_block());
#endif
    assert(!ep.l34.engine_on && !(cfg&1) && !ep.offload_closed);
    run_work(&ep.offload_retire_work);assert(ep.offload_closed);cases++;

    reset();ep.offload_stopping=true;
    assert(luna_data_offload_block()==-ENODEV && !register_writes && !schedules);cases++;
    reset();luna_omci.offload=NULL;
    assert(!luna_data_offload_block() && !register_writes && !luna_omci.offload_retry);cases++;
    reset();ep.offload_managed=false;
    assert(!luna_data_offload_block() && !register_writes && !schedules);cases++;
    reset();ep.l34.ready=false;
#ifdef HG1_OFFLOAD_IPMC
    assert(luna_data_offload_block()==-EAGAIN && ep.l34.inhibited && !register_writes);cases++;
#else
    assert(!luna_data_offload_block() && ep.l34.inhibited && !register_writes);cases++;
#endif

    /* Older adapters expose only the stronger full-retirement handshake. */
    static const struct luna_offload_ops legacy={.quiesce=rtl9602c_offload_quiesce,
        .resume=rtl9602c_offload_resume};
    reset();luna_omci.offload=&legacy;
    assert(luna_data_offload_block()==-EAGAIN && ep.l34.inhibited && !(cfg&1));
    assert(!ep.offload_closed && ep.l34.owners==2);
    run_work(&ep.offload_retire_work);assert(!luna_data_offload_block());cases++;

    /* An inhibitor arriving in either reset window must win over the
     * final enable, even though the install already holds the table lock. */
    for(unsigned point=1;point<=2;point++) {
        reset();cfg=0;ep.l34.engine_on=false;inhibit_at_reset=point;
        mutex_lock(&ep.l34.lock);
        assert(l34_engine_on(&ep.l34)==-EAGAIN);
        mutex_unlock(&ep.l34.lock);
        assert(ep.l34.inhibited && !ep.l34.engine_on && !(cfg&1));
        assert(ep.l34.owners==2 && ep.offload_retire_work.pending);cases++;
    }
}

static void live_service_vid(void)
{
    const struct kernel_param vp = { .arg = &onu_omci_id[OMCI_ID_WAN_VLAN] };
    const struct kernel_param identity = { .arg = &onu_omci_id[OMCI_ID_VENDOR] };
    char text[16];

    reset();
    assert(!onu_omci_id_ops.set("0x14\n", &vp));
    assert(onu_omci_id_ops.get(text, &vp) == 3 && !strcmp(text, "20\n"));
    assert(!data_suspends && !register_writes && !schedules && luna_data_admitted && luna_data.settle.seen);
    assert(onu_omci_id_ops.set("TEST", &identity) == -EBUSY);
    assert(onu_omci_id_ops.set("4095\n", &vp) == -EINVAL);
    assert(onu_omci_id_ops.set("4096\n", &vp) == -EINVAL);
    assert(onu_omci_id_ops.set("65536\n", &vp) == -EINVAL);
    assert(onu_omci_id_ops.set("invalid\n", &vp) == -EINVAL);
    assert(!register_writes && !schedules);
    luna_nic_reset_pending = true;
    assert(onu_omci_id_ops.set("80", &vp) == -EBUSY);
    luna_nic_reset_pending = false;
    luna_stopping = true;
    assert(onu_omci_id_ops.set("80", &vp) == -EBUSY);
    luna_stopping = false;
    assert(!packet_withdrawals && !optical_config_changes && luna_hg1_identity_staged); cases++;

    reset(); drop_disable = true;
    assert(onu_omci_id_ops.set("80\n", &vp) == -EIO);
    assert(onu_omci_id_ops.get(text, &vp) == 3 && !strcmp(text, "20\n"));
    assert(get_unaligned_be16(test_onu.id.wan_vlan) == 20);
    assert(cfg & BIT(0));
    assert(!packet_withdrawals && !data_suspends && !flushes && luna_data_admitted && luna_data.settle.seen); cases++;

#ifdef HG1_OFFLOAD_IPMC
    reset(); fail_groups = 1;
    assert(onu_omci_id_ops.set("80\n", &vp) == -EIO);
    assert(onu_omci_id_ops.get(text, &vp) == 3 && !strcmp(text, "20\n"));
    assert(get_unaligned_be16(test_onu.id.wan_vlan) == 20);
    assert(ep.l34.inhibited && !ep.offload_closed && ep.l34.groups);
    assert(!packet_withdrawals && luna_data_admitted && luna_data.settle.seen);
    assert(vid_worker_waits == 1 && !luna_omci.offload_vid_hold);
    fail_groups = 0;
    assert(onu_omci_id_ops.set("80\n", &vp) == -EIO);
    run_work(&ep.offload_retire_work);
    assert(ep.offload_closed && !ep.l34.groups);
    assert(!onu_omci_id_ops.set("80\n", &vp));
    assert(get_unaligned_be16(test_onu.id.wan_vlan) == 80);
    cases++;
#endif
    reset(); vid_before_withdrawal = 20;
    assert(!onu_omci_id_ops.set("80\n", &vp));
#ifdef HG1_OFFLOAD_IPMC
    assert(ep.offload_closed && !ep.l34.groups && vid_worker_waits == 1);
#else
    assert(!vid_worker_waits && !ep.offload_closed);
#endif
    assert(!luna_omci.offload_vid_hold);
    assert(onu_omci_id_ops.get(text, &vp) == 3 && !strcmp(text, "80\n"));
    assert(get_unaligned_be16(test_onu.id.wan_vlan) == 80);
    assert(data_suspends == 1 && packet_withdrawals == 1);
    assert(!luna_data_admitted && !luna_receive_admitted && !luna_data.armed.installed);
    assert(!luna_data.settle.seen);
    assert(!luna_ploam.data_installed && !gpon_data_installed && luna_omci.offload_retry);
    assert(fsm_running && luna_activation_ready && luna_hg1_identity_staged && !optical_config_changes);
    assert(test_onu.mib_epoch == 17 && test_onu.mib_value_gen == 23);
    assert(!memcmp(test_onu.id.vendor_id, luna_omci_id.vendor_id, 4));
    vid_before_withdrawal = 80;
    assert(!onu_omci_id_ops.set("20", &vp));
    assert(get_unaligned_be16(test_onu.id.wan_vlan) == 20);
    assert(onu_omci_id_ops.get(text, &vp) == 3 && !strcmp(text, "20\n")); cases++;

    reset(); luna_activation_ready = false; luna_omci.onu = NULL;
    assert(!onu_omci_id_ops.set("4094", &vp));
    assert(onu_omci_id_ops.get(text, &vp) == 5 && !strcmp(text, "4094\n"));
    assert(!luna_data.settle.seen);
    assert(!onu_omci_id_ops.set("0", &vp));
    assert(onu_omci_id_ops.get(text, &vp) == 2 && !strcmp(text, "0\n"));
    assert(!register_writes && !schedules && !packet_withdrawals);
    assert(luna_hg1_identity_staged && !optical_config_changes); cases++;

    reset(); luna_hg1 = false;
    assert(!onu_omci_id_ops.set("0x50", &vp));
    assert(onu_omci_id_ops.get(text, &vp) == 5 && !strcmp(text, "0x50\n"));
    assert(get_unaligned_be16(test_onu.id.wan_vlan) == 80);
    assert(test_onu.mib_epoch == 18 && test_onu.mib_value_gen == 24);
    assert(!register_writes && !schedules && !packet_withdrawals); cases++;
}

#ifdef HG1_OFFLOAD_MIPS
static void number(unsigned n)
{
    char text[16];unsigned i=sizeof(text)-1;text[i]=0;
    do{text[--i]='0'+n%10;n/=10;}while(n);
    puts(text+i);
}
#endif
int main(void)
{
#ifdef HG1_OFFLOAD_IPMC
    puts("Optional IP multicast gate policy: full acknowledgement required.");
#endif
    reset();
    isolated_ingress = false;
    assert(!rtl9602c_offload_quiesce(&ep, true));
    rtl9602c_offload_resume(&ep);
    assert(ep.l34.inhibited && ep.offload_closed && !ep.l34.engine_on);
    cases++;
    crypto_gate();
    live_service_vid();
    lifecycle(); faults(); nic_reset(); optical_stop(); admin_stop();
    wan_events(); wan_cleanup_faults();
#ifndef HG1_OFFLOAD_MIPS
    install_interleaving();
    printf("Offload retirement: %u lifecycle, fault and concurrency scenarios passed\n", cases);
#else
    puts("Offload retirement: MIPS lifecycle and fault scenarios passed");
    number(cases);
#endif
    return 0;
}
