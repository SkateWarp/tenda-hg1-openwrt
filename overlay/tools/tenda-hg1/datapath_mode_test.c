/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "hg1_datapath.h"

struct kernel_param { void *arg; };
struct net_device { bool running; };
struct rtl9602c_eth {
    struct net_device *ndev, *wan_ndev;
    bool hw_up, terminal, in_recovery, recovery_error, hg1_policy_incomplete;
};
static struct net_device lan, wan;
static struct rtl9602c_eth eth = { .ndev = &lan, .wan_ndev = &wan }, *g_ep;
static int rtl9602c_pon_lock, rtl9602c_l34_tc_mutex;
static bool rtnl, is_hg1 = true, packet_enabled;
static int retire_result, notifications, switch_failures, switch_calls, fis, begins, aborts, ends;
static bool paused;
#define IS_MODULE(x) 1
#define CONFIG_GPON_FLOW_OFFLOAD 1
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
#define rtnl_lock() do { assert(!rtnl); rtnl = true; } while (0)
#define rtnl_unlock() do { assert(rtnl && !rtl9602c_pon_lock); rtnl = false; } while (0)
#define mutex_lock(p) do { assert(rtnl && !*(p)); *(p) = 1; } while (0)
#define mutex_unlock(p) do { assert(rtnl && *(p)); *(p) = 0; } while (0)
#define rtl9602c_pon_call(fn, fallback) fn()
#define rtl9602c_pon_notify(fn, ...) fn(__VA_ARGS__)
static int luna_gpon_nic_reset_begin(void) { assert(!paused); begins++; paused=true; return 0; }
static void luna_gpon_nic_reset_end(void) { assert(paused); ends++; paused=false; }
static void luna_gpon_nic_reset_abort(void) { assert(paused); aborts++; paused=false; }
static void luna_gpon_packet_enable(bool enabled)
{
    assert(rtnl && rtl9602c_pon_lock); notifications++; packet_enabled=enabled;
}
#include "hg1_kind.inc"
static int rtl9602c_sw_vlan_policy(struct rtl9602c_eth *ep, enum hg1_datapath_mode mode, bool strict)
{
    assert(ep==&eth && rtnl && rtl9602c_pon_lock && rtl9602c_l34_tc_mutex && paused && strict);
    switch_calls++;
    if (switch_failures) { switch_failures--; return -EIO; }
    fis=mode; return 0;
}
static bool netif_running(const struct net_device *dev) { return dev->running; }
static bool of_machine_is_compatible(const char *name) { return is_hg1 && !strcmp(name, "tenda,hg1"); }
static bool sysfs_streq(const char *a, const char *b)
{
    size_t n = strlen(b);
    return !strncmp(a, b, n) && (!a[n] || !strcmp(a + n, "\n"));
}
static int kstrtobool(const char *val, bool *enable)
{
    if (sysfs_streq(val, "Y") || sysfs_streq(val, "1")) *enable = true;
    else if (sysfs_streq(val, "N") || sysfs_streq(val, "0")) *enable = false;
    else return -EINVAL;
    return 0;
}
static int rtl9602c_l34_retire_edge(struct rtl9602c_eth *ep)
{
    assert(ep == &eth && rtnl && rtl9602c_pon_lock && rtl9602c_l34_tc_mutex);
    return retire_result;
}

#include "hg1_mode_ops.inc"

static void check(const char *expected, const char *legacy, bool bridge, bool raw)
{
    char buf[32];
    assert(hg1_mode_get(buf, NULL) > 0 && !strcmp(buf, expected));
    assert(hg1_passthrough_get(buf, NULL) > 0 && !strcmp(buf, legacy));
    assert(hg1_vlan_passthrough() == bridge && hg1_raw_tags() == raw);
    assert(!rtnl && !rtl9602c_pon_lock && !rtl9602c_l34_tc_mutex);
}

int main(void)
{
    char buf[8];
    check("managed\n", "N\n", false, false);
    assert(hg1_mode_set("manual", NULL) == -EBUSY);
    g_ep = &eth;
    lan.running = true;
    assert(hg1_mode_set("manual", NULL) == -EBUSY);
    lan.running = false; wan.running = true;
    assert(hg1_mode_set("manual", NULL) == -EBUSY);
    wan.running = false; retire_result = -EIO;
    assert(hg1_mode_set("manual", NULL) == -EIO);
    is_hg1 = false;
    assert(hg1_mode_set("manual", NULL) == -EOPNOTSUPP);
    is_hg1 = true; retire_result = 0;
    assert(hg1_mode_set("other", NULL) == -EINVAL && notifications == 0);
    assert(hg1_l34_ingress_isolated_get(buf, NULL) == 2 && !strcmp(buf, "N\n"));
    assert(hg1_l34_ingress_isolated_set("Y", NULL) == -EPERM);
    assert(!hg1_mode_set("manual\n", NULL));
    check("manual\n", "manual\n", false, true);
    assert(!packet_enabled && notifications == 1);
    assert(!hg1_passthrough_set("Y", NULL));
    check("passthrough\n", "Y\n", true, true);
    assert(hg1_passthrough_set("?", NULL) == -EINVAL);
    /* Old port-policy restores the string it read before a failed apply. */
    assert(!hg1_passthrough_set("manual\n", NULL));
    check("manual\n", "manual\n", false, true);
    assert(!hg1_passthrough_set("N", NULL));
    check("managed\n", "N\n", false, false);
    assert(packet_enabled && notifications == 4);
    assert(!hg1_mode_set("passthrough", NULL));
    assert(!hg1_mode_set("managed", NULL));
    check("managed\n", "N\n", false, false);
    eth.hw_up = true;
    assert(!hg1_mode_set("manual", NULL));
    assert(fis==HG1_MANUAL && switch_calls==1 && begins==1 && ends==1);
    assert(hg1_passthrough_get(buf, NULL)>0 && !strcmp(buf,"manual\n"));
    assert(!hg1_passthrough_set("1", NULL));
    assert(fis==HG1_PASSTHROUGH);
    assert(!hg1_passthrough_set(buf, NULL));
    assert(fis==HG1_MANUAL);
    assert(!hg1_passthrough_set("0", NULL));
    assert(fis==HG1_MANAGED);
    switch_failures=1;
    assert(hg1_mode_set("manual", NULL)==-EIO);
    check("managed\n","N\n",false,false);
    assert(!eth.hg1_policy_incomplete && fis==HG1_MANAGED && !aborts);
    switch_failures=2;
    assert(hg1_mode_set("manual", NULL)==-EIO);
    assert(eth.hg1_policy_incomplete && aborts==1);
    assert(!hg1_mode_set("managed", NULL));
    assert(!eth.hg1_policy_incomplete && fis==HG1_MANAGED && begins==ends+aborts);
    puts("Mode ABI, retirement failures, optical packet policy and fixed isolation capability passed");
    return 0;
}
