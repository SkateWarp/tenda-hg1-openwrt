/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define HG1_WATCH_TEST
#include "watch.c"

#define FAKE_ROOT 0x81001000u
#define FOREIGN 0x80100000u

struct task_struct { int unused; };
struct sock { int unused; };
static struct task_struct fake_task;
static struct sock socket;
static char request_data[4];
static address targets[OPERATIONS];
static u32 flags_state, stores, samples, forwarded;
static u32 root_word, table_word, bad_address, set_contract_bad, worker_fail;
static u32 rebind_at_create, close_during_sleep, retry_close_during_sleep, sleep_count;
static int (*worker_fn)(void *);
static unsigned long worker_start_count;
volatile u32 jiffies;

static u32 irq_save(void)
{
    u32 old = flags_state;
    flags_state &= ~1u;
    return old;
}

static void irq_restore(u32 flags)
{
    flags_state = (flags_state & ~1u) | (flags & 1);
}

static u32 read_word(u32 where)
{
    assert(!(flags_state & 1));
    if (where == bad_address)
        return 0xffffffffu;
    if (where == ROOT_POINTER)
        return root_word;
    if (where == root_word + 4)
        return table_word;
    if (where == 0x80925078u)
        return set_contract_bad ? 0x0a000000 : 0x02000000;
    if (where == 0x8092507cu)
        return 0x27e8;
    if (where == 0x80925080u)
        return 0x3726;
    if (where == SET_HANDLER)
        return 0x27bdf710;
    if (where == 0x801729f4u)
        return 0x24023103;
    if (where == 0x80175d04u)
        return 0x0c055493;
    for (u32 i = 0; i < AUTO_DIS_TX_OPTION; ++i) {
        u32 start = hooks[i].wrapper;
        if (where >= start && where < start + 40) {
            const u32 code[] = { 0x3c028096, 0x8c420ae0, 0x8c420004,
                0x8c590000 | hooks[i].offset, 0x17200003, 0x24020012,
                0x03e00008, 0, 0x03200008, 0 };
            return code[(where - start) / 4];
        }
    }
    assert(where == 0xb800330c || where == 0xb8003308 || where == 0xbb000048
           || where == 0xbb00004c || where == 0xbb023018);
    return ++samples;
}

static enum operation index_for_slot(u32 where)
{
    for (u32 i = 0; i < OPERATIONS; ++i)
        if (slot(i) == where)
            return i;
    assert(0);
    return OPERATIONS;
}

static address read_slot(u32 where)
{
    assert(!(flags_state & 1));
    return targets[index_for_slot(where)];
}

static void write_slot(u32 where, address target)
{
    assert(!(flags_state & 1));
    ++stores;
    targets[index_for_slot(where)] = target;
}

static int forward_value(u32 value)
{
    ++forwarded;
    ++jiffies;
    return -(int)value;
}

static int forward_pair(u32 pin, u32 value)
{
    assert(pin == 0 || pin == 13 || pin == 34);
    return forward_value(value);
}

static int forward_set(struct sock *sock, int option, void *data, unsigned int length)
{
    assert(sock == &socket && data == request_data && length == 4);
    ++forwarded;
    if (option == AUTO_DIS_TX_SELECTOR)
        return ((one_arg)targets[AUTO_DIS_TX])(3);
    return 7;
}

static address original(enum operation op)
{
    if (op == AUTO_DIS_TX_OPTION)
        return (address)forward_set;
    if (op == PON_MODE || op == AUTO_DIS_TX)
        return (address)forward_value;
    return (address)forward_pair;
}

struct task_struct *kthread_create(int (*fn)(void *), void *data, const char *name, ...)
{
    assert(flags_state & 1);
    assert(!data && strcmp(name, "hg1-start-watch") == 0);
    worker_fn = fn;
    if (rebind_at_create)
        targets[GPIO_DIR] = FOREIGN;
    return worker_fail ? (struct task_struct *)(address)-12 : &fake_task;
}

int wake_up_process(struct task_struct *task)
{
    assert(task == &fake_task && (flags_state & 1));
    ++worker_start_count;
    return 1;
}

void msleep(unsigned int ms)
{
    assert(flags_state & 1);
    ++sleep_count;
    jiffies += (ms + 9) / 10;
    if (close_during_sleep && inflight) {
        close_during_sleep = 0;
        leave(&events[0], -8);
    }
    if (retry_close_during_sleep) {
        retry_close_during_sleep = 0;
        assert(hg1_startup_watch_close() == -22);
    }
}

int printk(const char *format, ...)
{
    assert(flags_state & 1);
    assert(!running || strstr(format, "HG1START_ARM"));
    return 0;
}

static void reset(void)
{
    memset(events, 0, sizeof(events));
    memset(counts, 0, sizeof(counts));
    for (u32 i = 0; i < OPERATIONS; ++i)
        targets[i] = expected_target(i);
    used = dropped = inflight = order = running = sealed = 0;
    start_tick = stop_tick = root_at_start = started = 0;
    unusual_entry = unusual_return = 0;
    root_word = FAKE_ROOT;
    table_word = MAPPER;
    flags_state = 1;
    bad_address = 0;
    set_contract_bad = worker_fail = rebind_at_create = close_during_sleep = 0;
    retry_close_during_sleep = 0;
    stores = samples = forwarded = sleep_count = jiffies = 0;
    worker_start_count = 0;
    worker_fn = NULL;
}

static void arm(void)
{
    assert(hg1_startup_watch_init() == 0);
    assert(stores == OPERATIONS && running && !sealed && worker_start_count == 1);
    for (u32 i = 0; i < OPERATIONS; ++i)
        assert(targets[i] == observers[i]);
}

static void restored(void)
{
    for (u32 i = 0; i < OPERATIONS; ++i)
        assert(targets[i] == expected_target(i));
    assert(!running && sealed && started);
}

int main(void)
{
    reset();
    root_word = 0x82000000u;
    assert(hg1_startup_watch_init() == -19 && stores == 0 && !worker_start_count);
    reset();
    root_word += 2;
    assert(hg1_startup_watch_init() == -19 && stores == 0);
    reset();
    table_word += 4;
    assert(hg1_startup_watch_init() == -19 && stores == 0);
    reset();
    bad_address = hooks[PON_MODE].wrapper + 12;
    assert(hg1_startup_watch_init() == -19 && stores == 0);
    reset();
    set_contract_bad = 1;
    assert(hg1_startup_watch_init() == -19 && stores == 0);
    reset();
    worker_fail = 1;
    assert(hg1_startup_watch_init() == -12 && stores == 0 && !worker_start_count);
    reset();
    rebind_at_create = 1;
    assert(hg1_startup_watch_init() == 0 && stores == 0 && !running);
    assert(worker_fn(NULL) == 0 && !sleep_count && worker_start_count == 1);

    reset();
    arm();
    assert(((set_option)targets[AUTO_DIS_TX_OPTION])(&socket, 1, request_data, 4) == 7);
    assert(!used && forwarded == 1);
    assert(((set_option)targets[AUTO_DIS_TX_OPTION])(&socket, 0x3103, request_data, 4) == -3);
    assert(events[0].operation == AUTO_DIS_TX_OPTION && events[0].first == 0x3103);
    assert(events[0].second == 4 && counts[AUTO_DIS_TX_OPTION] == 1);
    assert(events[1].operation == AUTO_DIS_TX && events[1].first == 3);
    assert(events[0].entered == 1 && events[1].entered == 2);
    assert(events[1].returned == 3 && events[0].returned == 4);
    assert(events[0].result == -3 && counts[AUTO_DIS_TX] == 1);
    flags_state = 0;
    assert(((two_args)targets[GPIO_SELECT])(34, 2) == -2 && !flags_state);
    assert(events[2].first == 34 && events[2].second == 2);
    flags_state = 1;
    assert(((two_args)targets[GPIO_DATA])(0, 1) == -1);
    assert(((two_args)targets[GPIO_DIR])(13, 1) == -1);
    assert(events[3].operation == GPIO_DATA && events[4].operation == GPIO_DIR);
    assert(hg1_startup_watch_close() == 0);
    restored();
    assert(hg1_startup_watch_close() == -22 && hg1_startup_watch_init() == -19);
    assert(worker_fn(NULL) == 0 && !sleep_count);

    reset();
    arm();
    targets[PON_MODE] = FOREIGN;
    root_word += 0x200;
    assert(hg1_startup_watch_close() == -5 && targets[PON_MODE] == FOREIGN);
    assert(stores == 2 * OPERATIONS - 1);
    reset();
    arm();
    for (u32 i = 0; i < CAPACITY + 2; ++i)
        assert(watch_pon_mode(5) == -5);
    assert(counts[PON_MODE] == CAPACITY + 2 && dropped == 2 && forwarded == CAPACITY + 2);
    assert(hg1_startup_watch_close() == -5);
    restored();

    reset();
    arm();
    struct event *entry = enter(GPIO_DIR, 13, 1, 0);
    assert(entry && inflight == 1);
    close_during_sleep = 1;
    retry_close_during_sleep = 1;
    assert(hg1_startup_watch_close() == 0 && sleep_count == 1);
    assert(entry->returned && entry->result == -8);
    restored();
    reset();
    arm();
    entry = enter(AUTO_DIS_TX, 1, 0, 0);
    assert(hg1_startup_watch_close() == -5 && sleep_count == 10);
    leave(entry, 12);
    assert(!entry->returned && inflight == 1);
    restored();

    reset();
    jiffies = 0xfffffff0;
    arm();
    jiffies += WINDOW_TICKS - 1;
    assert(worker_fn(NULL) == 0);
    assert(sleep_count == 1 && stop_tick - start_tick >= WINDOW_TICKS);
    restored();
    puts("PASS: preflight, race refusal, forwarding, nesting, IRQs, conflicts, overflow, drain, and cutoff");
    return 0;
}
