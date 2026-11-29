/* SPDX-License-Identifier: GPL-2.0-only */
/* Production page-counter and polling functions at a modeled register boundary.
 * Host threads exercise transaction serialization; they do not model the ASIC. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#ifndef HG1_PAGE_MIPS
#include <pthread.h>
#include <sched.h>
static pthread_mutex_t luna_sid_page_lock = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local bool held;
#define spin_lock_irqsave(lock, flags) do { \
    (flags) = 0; assert(!held); assert(!pthread_mutex_lock(lock)); held = true; \
} while (0)
#define spin_unlock_irqrestore(lock, flags) do { \
    (void)(flags); assert(held); held = false; assert(!pthread_mutex_unlock(lock)); \
} while (0)
#else
static bool held;
static int luna_sid_page_lock;
#define spin_lock_irqsave(lock, flags) do { (void)(lock); (flags) = 0; assert(!held); held = true; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(lock); (void)(flags); assert(held); held = false; } while (0)
#endif
typedef uint8_t u8;
typedef uint32_t u32;
#define BIT(n) (1u << (n))
struct reg { u32 off; };
struct hwio { int unused; };
static const struct hwio pi_io;
static struct { unsigned classify_sid_num; } chip, *swc = &chip;
static unsigned control_off, count_off;
#define PI_PONIP_DBG_CTRL_US control_off
#define PI_PONIP_SID_USED_PAGE_CNT_US count_off
static u32 control, pages[128];
#define PI_DRN_CMD 0x20e4u
static unsigned drain_pre_busy, drain_post_busy, drain_writes, drain_selector;
static bool testing_drain;
static unsigned pre_busy, post_busy, remaining, requests, samples, pauses, resets;
static bool active, interleave;
static unsigned cases;

static void boundary(void)
{
    assert(held);
#ifndef HG1_PAGE_MIPS
    if (interleave) sched_yield();
#endif
}
static u32 pi_rd(u32 off)
{
    if (off == PI_DRN_CMD) {
        unsigned *busy = drain_writes ? &drain_post_busy : &drain_pre_busy;
        if (*busy) { (*busy)--; return BIT(0); }
        return 0;
    }
    boundary();
    if (off == count_off) {
        assert(!active);
        samples++;
        return pages[control & 0x7f];
    }
    assert(off == control_off);
    if (active) {
        if (remaining) { remaining--; return control | BIT(9); }
        active = false;
    } else if (pre_busy) {
        pre_busy--;
        return control | BIT(9);
    }
    return control;
}
static void pi_wr(u32 off, u32 value)
{
    if (off == PI_DRN_CMD) {
        assert(!drain_pre_busy && !drain_writes);
        assert(value == (BIT(1) | BIT(2) | (drain_selector << 3)));
        drain_writes++;
        return;
    }
    boundary();
    assert(off == control_off);
    if (value == 0x00086000u) {
        resets++; active = false; control = value; return;
    }
    assert(!active && !pre_busy);
    assert((value & ~0x7fu) == (0x00086000u | BIT(7)));
    control = value;
    remaining = post_busy;
    active = true;
    requests++;
}
static struct reg reg_make(u32 off) { return (struct reg){off}; }
static u32 reg_at(struct reg reg) { return reg.off; }
static int reg_rc(struct reg reg) { (void)reg; return 0; }
static u32 hwio_rd(const struct hwio *io, u32 off) { (void)io; return pi_rd(off); }
static void hwio_wr(const struct hwio *io, u32 off, u32 value) { (void)io; pi_wr(off, value); }
static void pi_pause_1us(void) { if (!testing_drain) boundary(); pauses++; }
#include "page_functions.inc"

static void queue_drain_timeout(void)
{
    testing_drain = true;
    for (unsigned qid = 32; qid <= 33; qid++) {
        const unsigned waits[] = {0, 1, 9999, 10000, 10001};
        for (unsigned pre = 0; pre < 5; pre++) for (unsigned post = 0; post < 5; post++) {
            const char *stage = NULL;
            drain_selector = qid;
            drain_writes = 0;
            drain_pre_busy = waits[pre];
            drain_post_busy = waits[post];
            int rc = luna_queue_drain_wait(qid, &stage);
            if (waits[pre] >= 10000) {
                assert(rc == -ETIMEDOUT && !drain_writes && !strcmp(stage, "pre-submit"));
            } else if (waits[post] >= 10000) {
                assert(rc == -ETIMEDOUT && drain_writes == 1 && !strcmp(stage, "post-submit"));
            } else {
                assert(!rc && drain_writes == 1 && !stage);
            }
            cases++;
        }
    }
    testing_drain = false;
}
static void reset(unsigned family)
{
    assert(!held);
    control_off = family ? 0x26e8 : 0x255c;
    count_off = family ? 0x26f0 : 0x2564;
    chip.classify_sid_num = 128;
    memset(pages, 0, sizeof(pages));
    control = 0x00086000;
    requests = samples = pauses = resets = 0;
    pre_busy = post_busy = remaining = 0;
    active = interleave = false;
}

static void boundaries(unsigned family)
{
    reset(family);
    for (unsigned sid = 0; sid < 128; sid++) {
        pages[sid] = (0x1fffu << 16) | sid;
        post_busy = sid % 3;
        u32 value = ~0u;
        assert(pi_sid_page_cnt(sid, &value) == (int)post_busy);
        assert(value == pages[sid]);
        assert(luna_flow_pages_idle(sid) == (sid ? -EAGAIN : 0));
        cases++;
    }
    for (unsigned used = 0; used <= 0x1fff; used++) {
        pages[1] = (0x1fffu << 16) | used;
        assert(luna_flow_pages_idle(1) == (used ? -EAGAIN : 0));
    }
    chip.classify_sid_num = 65;
    unsigned before = requests;
    for (unsigned sid = 65; sid < 256; sid++) {
        u32 value = ~0u;
        assert(pi_sid_page_cnt(sid, &value) == -EINVAL && !value);
    }
    chip.classify_sid_num = 256;
    u32 value = ~0u;
    assert(pi_sid_page_cnt(128, &value) == -EINVAL && !value);
    assert(requests == before);
    cases += 2;

    const unsigned waits[] = { 0, 1, 1999, 2000, 4001 };
    for (unsigned a = 0; a < 5; a++) for (unsigned b = 0; b < 5; b++) {
        reset(family);
        pre_busy = waits[a]; post_busy = waits[b];
        pages[3] = 0x12340007;
        u32 count = ~0u;
        int rc = pi_sid_page_cnt(3, &count);
        if (waits[a] >= 2000) {
            assert(rc == -ETIMEDOUT && !requests && !samples && !count);
        } else if (waits[b] >= 2000) {
            assert(rc == -ETIMEDOUT && requests == 1 && !samples && !count);
        } else {
            assert(rc == (int)waits[b] && count == pages[3]);
            assert(requests == 1 && samples == 1);
        }
        assert(!held);
        cases++;
    }
    reset(family);
    post_busy = 6000;
    assert(luna_flow_pages_idle(1) == -ETIMEDOUT);
    assert(luna_flow_pages_idle(3) == -ETIMEDOUT);
    assert(requests == 1 && !samples); /* No second selector while busy. */
    remaining = post_busy = 0;
    pages[3] = 1;
    assert(luna_flow_pages_idle(3) == -EAGAIN);
    assert(requests == 2 && samples == 1);
    pi_sid_page_reset();
    assert(resets == 1 && control == 0x00086000u && !held);
    cases++;
}

#ifndef HG1_PAGE_MIPS
static void *reader(void *arg)
{
    unsigned sid = (uintptr_t)arg;
    for (unsigned i = 0; i < 10000; i++) {
        u32 count;
        assert(pi_sid_page_cnt(sid, &count) == 1);
        assert(count == (0x12340000u | sid));
    }
    return NULL;
}
static void *resetter(void *arg)
{
    (void)arg;
    for (unsigned i = 0; i < 10000; i++) pi_sid_page_reset();
    return NULL;
}
static void concurrent_readers(unsigned family)
{
    reset(family);
    pages[1] = 0x12340001; pages[64] = 0x12340040;
    post_busy = 1; interleave = true;
    pthread_t threads[3];
    assert(!pthread_create(&threads[0], NULL, reader, (void *)(uintptr_t)1));
    assert(!pthread_create(&threads[1], NULL, reader, (void *)(uintptr_t)64));
    assert(!pthread_create(&threads[2], NULL, resetter, NULL));
    for (unsigned i = 0; i < 3; i++) assert(!pthread_join(threads[i], NULL));
    assert(requests == 20000 && samples == 20000 && resets == 10000);
    cases++;
}
#endif

int main(void)
{
    queue_drain_timeout();
    for (unsigned family = 0; family < 2; family++) {
        boundaries(family);
#ifndef HG1_PAGE_MIPS
        concurrent_readers(family);
#endif
    }
#ifndef HG1_PAGE_MIPS
    printf("SID page counter: %u scenarios, 60000 concurrent operations passed\n", cases);
#else
    puts("SID page counter: MIPS polling, range and occupancy scenarios passed");
#endif
    return 0;
}
