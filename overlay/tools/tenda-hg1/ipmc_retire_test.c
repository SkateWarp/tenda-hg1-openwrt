/* SPDX-License-Identifier: GPL-2.0-only */
/* Production multicast ownership code with injected LUT completion faults.
 * The boundary models ownership and acknowledgements, not switch forwarding. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define BIT(n) (1u << (n))
#define IPMC_GROUPS 4
#define L34_NETIF_LAN 1
#define SW_WAN_PVID 1
#define pr_warn_ratelimited(...) ((void)0)
#define pr_info(...) ((void)0)
#include "ipmc_registers.inc"
struct ipmc_hw { u32 grp, w[3]; u16 idx; };
struct ipmc_sg { u32 grp; unsigned parent; };
struct rtl9602c_ipmc {
    struct ipmc_hw hw[IPMC_GROUPS];
    struct ipmc_sg snap[IPMC_GROUPS];
    unsigned want[IPMC_GROUPS], vif_vid[IPMC_GROUPS];
    u32 hw_next[IPMC_GROUPS][3];
    unsigned n_hw, n_want, installs, removals, failures;
    bool uncertain;
};
struct rtl9602c_l34 { unsigned lock; struct rtl9602c_ipmc ipmc; };
static struct { unsigned n_copper; } swm = { 1 };
struct rtl9602c_eth { struct rtl9602c_l34 l34; typeof(swm) *swm; };
static struct rtl9602c_eth ep;
static int add_error, delete_error;
static bool return_index, live, delete_effect;
static unsigned deletes, cases;
static void mutex_lock(unsigned *lock) { assert(!*lock); *lock = 1; }
static void mutex_unlock(unsigned *lock) { assert(*lock); *lock = 0; }
static u32 l34_rd(struct rtl9602c_l34 *l, unsigned r)
{ assert(l->lock && r == SW_LUT_CFG); return 0; }
static void l34_wr(struct rtl9602c_l34 *l, unsigned r, u32 v)
{ assert(l->lock && (r == SW_LUT_CFG || r == IPMC_TRAN(1))); (void)v; }
static u32 l34_ipmc_tran_encode(u8 lan, unsigned n) { return lan | n; }
static int sw_vlan_read(struct rtl9602c_l34 *l, u16 vid, u32 *word)
{ assert(l->lock); *word = vid; return 0; }
static u16 l34_vlan_lut_key(u32 word, u16 vid, bool *ivl)
{ (void)word; *ivl = true; return vid; }
static void l34_l3mc_encode(u32 *w, u32 grp, u16 key, bool ivl, u8 lan, unsigned n)
{ w[0] = grp; w[1] = key; w[2] = ivl | lan | n; }
static int ipmc_lut_add(struct rtl9602c_l34 *l, struct ipmc_hw *h)
{
    assert(l->lock && h->idx == 0xffff);
    if (return_index) h->idx = 31;
    live = add_error != -ENOSPC;
    return add_error;
}
static int ipmc_lut_del(struct rtl9602c_l34 *l, const struct ipmc_hw *h)
{
    assert(l->lock && h->idx == 31); deletes++;
    if (!delete_error || delete_effect) live = false;
    return delete_error;
}
#include "ipmc_ownership.inc"

static void reset(void)
{
    memset(&ep, 0, sizeof(ep)); ep.swm = &swm;
    ep.l34.ipmc.snap[0].grp = 0xef000001;
    ep.l34.ipmc.vif_vid[0] = 500;
    add_error = delete_error = 0;
    return_index = true; live = delete_effect = false; deletes = 0;
}
static void install(void)
{
    mutex_lock(&ep.l34.lock);
    ipmc_apply(&ep, &ep.l34.ipmc, 1);
    mutex_unlock(&ep.l34.lock);
}
int main(void)
{
    reset(); install();
    assert(ep.l34.ipmc.n_hw == 1 && live && ep.l34.ipmc.installs == 1);
    assert(!rtl9602c_ipmc_quiesce(&ep) && !live && !ep.l34.ipmc.n_hw); cases++;

    for (unsigned error = 0; error < 2; error++) {
        reset(); add_error = error ? -ETIMEDOUT : -EIO;
        install();
        assert(!live && !ep.l34.ipmc.uncertain && !ep.l34.ipmc.n_hw);
        assert(deletes == 1 && !ep.l34.ipmc.installs);
        assert(!rtl9602c_ipmc_quiesce(&ep)); cases++;

        for (unsigned after = 0; after < 2; after++) {
            reset(); add_error = error ? -ETIMEDOUT : -EIO;
            delete_error = -ETIMEDOUT; delete_effect = after;
            install();
            assert(ep.l34.ipmc.n_hw == 1 && !ep.l34.ipmc.uncertain);
            assert(!ep.l34.ipmc.installs && ep.l34.ipmc.hw[0].idx == 31);
            for (unsigned retry = 0; retry < 3; retry++)
                assert(rtl9602c_ipmc_quiesce(&ep) == -EIO && ep.l34.ipmc.n_hw == 1);
            delete_error = 0;
            assert(!rtl9602c_ipmc_quiesce(&ep) && !live && !ep.l34.ipmc.n_hw);
            cases++;
        }
    }
    reset(); add_error = -ENOSPC; return_index = false;
    install();
    assert(!live && !ep.l34.ipmc.uncertain && !deletes);
    assert(!rtl9602c_ipmc_quiesce(&ep)); cases++;

    reset(); add_error = -ETIMEDOUT; return_index = false;
    install();
    assert(live && ep.l34.ipmc.uncertain && !ep.l34.ipmc.n_hw && !deletes);
    for (unsigned retry = 0; retry < 3; retry++)
        assert(rtl9602c_ipmc_quiesce(&ep) == -EIO);
    cases++;
#ifndef HG1_OFFLOAD_MIPS
    printf("Multicast retirement: %u ownership and fault scenarios passed\n", cases);
#else
    puts("Multicast retirement: MIPS ownership and fault scenarios passed");
#endif
    return 0;
}
