/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "rtl9602c_l34_logic.h"
#include "hg1_datapath.h"

struct writer { unsigned calls, fail_at, last_index; u32 last[4]; };
static int write_row(void *opaque, u8 table, u16 index, const u32 *words, unsigned n)
{
    struct writer *w = opaque;
    (void)table;
    w->calls++;
    w->last_index = index;
    memset(w->last, 0, sizeof(w->last));
    memcpy(w->last, words, n * sizeof(*words));
    return w->calls == w->fail_at ? -5 : 0;
}

int main(void)
{
    unsigned i, p;
    const u32 ips[] = {0, 0xffffffff, 0xc633642a, 0xcb007108};
    for (i = 0; i < sizeof(ips)/sizeof(*ips); i++)
        for (p = 0; p <= 65535; p++) {
            /* V26 instructions: srl16; xor port; xor address; andi65535. */
            u32 oracle = ips[i] >> 16;
            oracle ^= p; oracle ^= ips[i]; oracle &= 65535;
            assert(l34_remote_hash(ips[i], p) == oracle);
        }
    for (p = 0; p < 4; p++) {
        unsigned mask = hg1_isolation_mask(p, 1);
        assert(mask & (1u << 3)); /* CPU reachable from each ingress */
        if (p < 2) assert(!(mask & (1u << 2))); /* copper cannot bypass bridge */
        if (p == 2) assert(!(mask & 3)); /* PON cannot bypass bridge */
    }
    for (p = 0; p < 2; p++) {
        u32 word = hg1_isolation_word(0xa5ffffff, 2*p, 1);
        assert((word & 0xffc00000) == (0xa5ffffff & 0xffc00000));
        assert((word & 0x7ff) == hg1_isolation_mask(2*p, 1));
        assert(((word >> 11) & 0x7ff) == hg1_isolation_mask(2*p+1, 1));
    }
    assert(hg1_isolation_mask(0, 0) == 0x7fb);
    assert(hg1_isolation_mask(1, 0) == 0x7fb);
    assert(hg1_isolation_mask(2, 0) == 0x7fc);
    assert(hg1_isolation_mask(3, 0) == 0x7ff);
    for (i = 1; i <= 65535; i++) {
        u32 ppp[1] = {0}, nh[1] = {0};
        l34_pppoe_encode(ppp, i);
        l34_nexthop_pppoe_encode(nh, 0, 0x321, 0, L34_NH_PPPOE_KEEP_OR_ADD);
        assert(ppp[0] == i);
        assert(nh[0] == (1u | (0x321u << 8) | (2u << 19)));
    }
    for (i = 0; i < 2; i++) {
        u32 n[3] = {0};
        l34_naptr_encode(n, 0xc0000264, 12345, 0, 54321, i);
        l34_naptr_restrict(n, 0xcb007108, 443);
        assert(n[0] == 0xc0000264);
        assert((n[1] & 65535) == 12345);
        assert((n[1] >> 16) == 0xbbb3);
        assert(((n[2] >> 20) & 3) == 2); /* restricted endpoint, not full cone */
        assert(((n[2] >> 19) & 1) == i);
        assert(((n[2] >> 3) & 65535) == 54321);
    }
    {
        u32 netif[4] = {0}, self[2] = {0};
        const u8 mac[] = {2,0,0,0,0,1};
        l34_netif_encode(netif, mac, 0xc633642a, 20);
        assert(l34_iface_blackholes(netif, self, 0xc633642a, 0));
        l34_rt_cpu_encode(self, 0xc633642a, 0);
        assert(!l34_iface_blackholes(netif, self, 0xc633642a, 0));
        assert(!l34_rt_is_cpu_self(self, 0xc633642b, 0));
        l34_field_set(netif, L34_NETIF_MTU_LSP, L34_NETIF_MTU_W, 1492);
        assert((netif[2] & 0x7ffe) == (1492 << 1));
    }
    {
        struct l34_prog_step steps[3] = {
            {.tbl=3,.idx=0,.words=4,.w={1,2,3,4}},
            {.tbl=0,.idx=1,.words=2,.w={5,6}},
            {.tbl=2,.idx=2,.words=1,.w={7}}
        };
        for (i = 1; i <= 3; i++) {
            struct writer w = {.fail_at=i};
            assert(l34_prog_run(steps,3,write_row,&w) != 0);
            assert(w.last_index == 0);
            assert(!(w.last[0]|w.last[1]|w.last[2]|w.last[3]));
        }
        struct writer w = {0};
        assert(l34_prog_run(steps,3,write_row,&w) == 0);
    }
    puts("PASS: actual RTL9602C source; remote restriction, PPPoE SID, /32 CPU route, MTU, rollback, port isolation");
    return 0;
}
