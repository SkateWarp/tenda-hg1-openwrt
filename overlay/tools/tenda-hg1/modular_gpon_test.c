/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>

typedef unsigned char u8;
struct omci_onu { int unused; };
struct net_device { u8 dev_addr[6]; };
struct rtl9602c_eth {
    void *pon_tx_disable;
    struct net_device *wan_ndev;
    void *sw;
    bool hw_up, rx_binding_required, pon_vlan_filter_ok, hg1_policy_incomplete;
};
struct luna_gpon_nic_ops {
    int (*luna_gpon_nic_reset_begin)(void);
    void (*luna_gpon_nic_reset_abort)(void);
    void (*luna_gpon_nic_reset_end)(void);
    int (*luna_gpon_shutdown)(void);
    int (*luna_omci_attach_rx)(struct omci_onu *, void *, u8, int, int,
                              const int *, int, const int *);
    void (*luna_omci_detach)(void *);
    void (*luna_omci_set_wan_mac)(const u8 *);
    void (*luna_gpon_packet_enable)(bool);
    void (*luna_gpon_vlan_filter_ok)(bool);
};

#define IS_MODULE(x) 1
#define DEFINE_MUTEX(name) pthread_mutex_t name = PTHREAD_MUTEX_INITIALIZER
#define mutex_lock(lock) assert(!pthread_mutex_lock(lock))
#define mutex_unlock(lock) assert(!pthread_mutex_unlock(lock))
#define smp_load_acquire(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define smp_store_release(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define READ_ONCE(v) (v)

#include "rtl9602c_pon.inc"

static struct net_device wan = { .dev_addr = { 2, 3, 4, 5, 6, 7 } };
static struct rtl9602c_eth nic = { .pon_tx_disable = &nic, .sw = &nic,
                                  .wan_ndev = &wan, .rx_binding_required = true };
static struct omci_onu onu;
static const int rtl9602c_offload_ops, rtl9602c_rx_ops;
static const int rtl9602c_eth_omci_send, rtl9602c_eth_tx_idle, rtl9602c_uni_admin_set;
static bool hg1_vlan_passthrough;
#define hg1_raw_tags() hg1_vlan_passthrough
static unsigned int omci_mds_seed = 89;
static int attach_error, start_error, reset_error;
static bool pause_start, vlan_filter_confirmed;
static sem_t worker_entered, resume_start, starting;
static atomic_uint attached, detached, started, linked, stopped, begins, ends, aborts;

static void rtl9602c_switch_pon_link(struct rtl9602c_eth *ep, bool up)
{
    assert(ep == &nic && up && ep->hw_up && started);
    assert(!rtl9602c_pon_present());
    linked++;
}

#include "pon_attach.inc"

static int attach(struct omci_onu *model, void *ep, u8 seed, int tx, int idle,
                  const int *offload, int admin, const int *rx)
{
    assert(model == &onu && ep == &nic && seed == omci_mds_seed);
    assert(tx == rtl9602c_eth_omci_send && idle == rtl9602c_eth_tx_idle);
    assert(offload == &rtl9602c_offload_ops && admin == rtl9602c_uni_admin_set && rx == &rtl9602c_rx_ops);
    assert(!rtl9602c_pon_present());
    attached++;
    return attach_error;
}

static void detach(void *ep)
{
    assert(ep == &nic && !rtl9602c_pon_present());
    detached++;
}

static void set_mac(const u8 *mac) { assert(mac == wan.dev_addr); }
static void enable_packets(bool enable) { assert(enable); }
static void set_vlan_filter(bool valid) { vlan_filter_confirmed = valid; }
static int begin(void) { begins++; return reset_error; }
static void end(void) { ends++; }
static void abort_reset(void) { aborts++; }
static int shutdown_pon(void) { assert(rtl9602c_pon_terminal); stopped++; return 0; }

static int start(void)
{
    assert(!rtl9602c_pon_present());
    assert(vlan_filter_confirmed == (nic.hw_up && nic.pon_vlan_filter_ok));
    started++;
    if (pause_start) {
        assert(!sem_post(&starting));
        assert(!sem_wait(&resume_start));
    }
    return start_error;
}

static const struct luna_gpon_nic_ops ops = {
    .luna_gpon_nic_reset_begin = begin, .luna_gpon_nic_reset_end = end,
    .luna_gpon_nic_reset_abort = abort_reset, .luna_gpon_shutdown = shutdown_pon,
    .luna_omci_attach_rx = attach, .luna_omci_detach = detach,
    .luna_omci_set_wan_mac = set_mac, .luna_gpon_packet_enable = enable_packets,
    .luna_gpon_vlan_filter_ok = set_vlan_filter,
};

static void *attach_thread(void *result)
{
    assert(!sem_post(&worker_entered));
    *(int *)result = rtl9602c_pon_attach(&ops, &onu, start);
    return NULL;
}

static void *shutdown_thread(void *result)
{
    assert(!sem_post(&worker_entered));
    *(int *)result = rtl9602c_nic_shutdown_pon();
    return NULL;
}

int main(void)
{
    pthread_t worker, reboot;
    int result, shutdown_result;

    assert(!sem_init(&worker_entered, 0, 0));
    assert(!sem_init(&resume_start, 0, 0));
    assert(!sem_init(&starting, 0, 0));
    assert(!rtl9602c_pon_present() && !rtl9602c_nic_reset_begin());
    rtl9602c_nic_reset_done(true);
    assert(!begins && !ends);
    assert(rtl9602c_pon_attach(&ops, &onu, start) == -ENODEV);
    rtl9602c_pon_nic = &nic;
    nic.hg1_policy_incomplete = true;
    assert(rtl9602c_pon_attach(&ops, &onu, start) == -EBUSY && !attached);
    nic.hg1_policy_incomplete = false;
    attach_error = -ENOMEM;
    assert(rtl9602c_pon_attach(&ops, &onu, start) == -ENOMEM);
    assert(!started && !detached && !rtl9602c_pon_present());
    attach_error = 0;
    start_error = -ETIMEDOUT;
    assert(rtl9602c_pon_attach(&ops, &onu, start) == -ETIMEDOUT);
    assert(started == 1 && detached == 1 && !rtl9602c_pon_present());
    start_error = 0;

    assert(!rtl9602c_nic_reset_begin());
    pause_start = true;
    assert(!pthread_create(&worker, NULL, attach_thread, &result));
    assert(!sem_wait(&worker_entered));
    assert(started == 1 && !rtl9602c_pon_present());
    nic.hw_up = true;
    nic.pon_vlan_filter_ok = true;
    rtl9602c_nic_reset_done(true);
    assert(!sem_wait(&starting));
    assert(!ends && !rtl9602c_pon_present());
    assert(!pthread_create(&reboot, NULL, shutdown_thread, &shutdown_result));
    assert(!sem_wait(&worker_entered));
    assert(!stopped && !rtl9602c_pon_present());
    assert(!sem_post(&resume_start));
    assert(!pthread_join(worker, NULL) && !pthread_join(reboot, NULL));
    assert(!result && !shutdown_result && linked == 1 && stopped == 1);
    assert(rtl9602c_nic_reset_begin() == -ESHUTDOWN);
    assert(rtl9602c_pon_attach(&ops, &onu, start) == -ESHUTDOWN);

    /* A fresh simulated boot with an already published optical owner. */
    rtl9602c_pon_terminal = false;
    reset_error = -ETIMEDOUT;
    assert(rtl9602c_nic_reset_begin() == -ETIMEDOUT);
    assert(!pthread_mutex_trylock(&rtl9602c_pon_lock));
    mutex_unlock(&rtl9602c_pon_lock);
    reset_error = 0;
    assert(!rtl9602c_nic_reset_begin());
    rtl9602c_nic_reset_done(false);
    assert(!rtl9602c_nic_reset_begin());
    rtl9602c_nic_reset_done(true);
    assert(begins == 3 && aborts == 1 && ends == 1);
    puts("GPON absence, failed attach, reset/attach, attach/shutdown and retry passed");
    return 0;
}
