/* SPDX-License-Identifier: MIT */
/* Observe the SDK mapper used by the pinned V26 UP kernel. */
typedef unsigned int u32;
typedef unsigned long address;
typedef int (*one_arg)(u32);
typedef int (*two_args)(u32, u32);
struct sock;
typedef int (*set_option)(struct sock *, int, void *, unsigned int);

struct task_struct;
extern struct task_struct *kthread_create(int (*fn)(void *), void *data,
                                          const char *name, ...);
extern int wake_up_process(struct task_struct *);
extern int printk(const char *, ...);
extern void msleep(unsigned int);
extern volatile u32 jiffies;

enum operation {
    AUTO_DIS_TX,
    PON_MODE,
    GPIO_DATA,
    GPIO_DIR,
    GPIO_SELECT,
    AUTO_DIS_TX_OPTION,
    OPERATIONS,
};

#define CAPACITY 48u
#define WINDOW_TICKS 15000u
#define MAPPER 0x80922920u
#define ROOT_POINTER 0x80960ae0u
#define SET_HANDLER_SLOT 0x80925084u
#define SET_HANDLER 0x80171a40u
#define AUTO_DIS_TX_SELECTOR 0x3103

struct hook {
    u32 wrapper, offset, target;
};
static const struct hook hooks[AUTO_DIS_TX_OPTION] = {
    { 0x8015524c, 0x8f4, 0x8013ce78 },
    { 0x8015a49c, 0x668, 0x8013a488 },
    { 0x8015e008, 0xdec, 0x80146de4 },
    { 0x8015df90, 0xde0, 0x80146eb0 },
    { 0x8015df40, 0xdd8, 0x80146fec },
};

struct pads {
    u32 data, dir, select0, select1, mode;
};
struct event {
    u32 operation, first, second, caller, entered, returned;
    u32 enter_tick, return_tick;
    int result;
    struct pads before, after;
};

static struct event events[CAPACITY];
static u32 counts[OPERATIONS];
static u32 used, dropped, inflight, order, running, sealed;
static u32 start_tick, stop_tick, root_at_start;
static u32 started;
/* Sticky and idempotent even when calls nest on the UP CPU. */
static volatile u32 unusual_entry, unusual_return;

#ifdef HG1_WATCH_TEST
static u32 irq_save(void);
static void irq_restore(u32);
static u32 read_word(u32);
static address read_slot(u32);
static void write_slot(u32, address);
static address original(enum operation);
#else
/* Same Status and hazard sequence as the reviewed stock GPIO observer. */
static u32 irq_save(void)
{
    u32 flags, scratch;
    __asm__ volatile(
        ".set push\n.set noreorder\n"
        "mfc0 %0, $12\n nop\n"
        "ori %1, %0, 31\n xori %1, %1, 31\n"
        "mtc0 %1, $12\n nop\n nop\n nop\n.set pop\n"
        : "=&r"(flags), "=&r"(scratch) : : "memory");
    return flags;
}

static void irq_restore(u32 flags)
{
    u32 current, enabled;
    __asm__ volatile(
        ".set push\n.set noreorder\n"
        "mfc0 %0, $12\n nop\n"
        "andi %1, %2, 1\n ori %0, %0, 31\n xori %0, %0, 31\n"
        "or %0, %0, %1\n mtc0 %0, $12\n nop\n nop\n nop\n.set pop\n"
        : "=&r"(current), "=&r"(enabled) : "r"(flags) : "memory");
}

static u32 irq_status(void)
{
    u32 status;
    __asm__ volatile("mfc0 %0, $12\n nop" : "=r"(status) : : "memory");
    return status;
}

static u32 read_word(u32 location) { return *(volatile u32 *)location; }
static address read_slot(u32 location) { return read_word(location); }
static void write_slot(u32 location, address target) { *(volatile u32 *)location = target; }
static address original(enum operation op)
{
    return op == AUTO_DIS_TX_OPTION ? SET_HANDLER : hooks[op].target;
}
#endif

static u32 slot(enum operation op)
{
    return op == AUTO_DIS_TX_OPTION ? SET_HANDLER_SLOT : MAPPER + hooks[op].offset;
}

static void sample(struct pads *value)
{
    value->data = read_word(0xb800330c);
    value->dir = read_word(0xb8003308);
    value->select0 = read_word(0xbb000048);
    value->select1 = read_word(0xbb00004c);
    value->mode = read_word(0xbb023018);
}

static u32 check_root(void)
{
    u32 root = read_word(ROOT_POINTER);
    if ((root & 3) || root < 0x80000000u || root > 0x81fffff8u)
        return 0;
    return read_word(root + 4) == MAPPER ? root : 0;
}

static int check_wrapper(enum operation op)
{
    const u32 expected[] = {
        0x3c028096, 0x8c420ae0, 0x8c420004, 0x8c590000 | hooks[op].offset,
        0x17200003, 0x24020012, 0x03e00008, 0, 0x03200008, 0,
    };
    u32 i;
    for (i = 0; i < sizeof(expected) / sizeof(*expected); ++i)
        if (read_word(hooks[op].wrapper + 4 * i) != expected[i])
            return 0;
    return 1;
}

static int check_set_handler(void)
{
    return read_word(0x80925078) >> 24 == 2 && read_word(0x8092507c) == 0x27e8
        && read_word(0x80925080) == 0x3726 && read_word(SET_HANDLER) == 0x27bdf710
        && read_word(0x801729f4) == 0x24023103 && read_word(0x80175d04) == 0x0c055493;
}

static struct event *enter(enum operation op, u32 first, u32 second, u32 caller)
{
    struct event *entry = (void *)0;
#ifndef HG1_WATCH_TEST
    if (irq_status() & 6) {
        if (running)
            unusual_entry = 1;
        return entry;
    }
#endif
    u32 flags = irq_save();
    if (!running)
        goto done;
    ++counts[op];
    if (used == CAPACITY) {
        ++dropped;
        goto done;
    }
    entry = &events[used++];
    entry->operation = op;
    entry->first = first;
    entry->second = second;
    entry->caller = caller;
    entry->entered = ++order;
    entry->enter_tick = jiffies;
    sample(&entry->before);
    ++inflight;
done:
    irq_restore(flags);
    return entry;
}

static void leave(struct event *entry, int result)
{
    u32 flags;
    if (!entry)
        return;
#ifndef HG1_WATCH_TEST
    if (irq_status() & 6) {
        unusual_return = 1;
        return;
    }
#endif
    flags = irq_save();
    if (!sealed) {
        sample(&entry->after);
        entry->result = result;
        entry->return_tick = jiffies;
        entry->returned = ++order;
        --inflight;
    }
    irq_restore(flags);
}

#define CALLER ((u32)(address)__builtin_return_address(0))

#define WATCH_ONE(name, op) \
static int name(u32 argument) \
{ \
    struct event *entry = enter(op, argument, 0, CALLER); \
    int result = ((one_arg)original(op))(argument); \
    leave(entry, result); \
    return result; \
}
WATCH_ONE(watch_auto_dis_tx, AUTO_DIS_TX)
WATCH_ONE(watch_pon_mode, PON_MODE)

#define WATCH_TWO(name, op) \
static int name(u32 pin, u32 value) \
{ \
    struct event *entry = enter(op, pin, value, CALLER); \
    int result = ((two_args)original(op))(pin, value); \
    leave(entry, result); \
    return result; \
}
WATCH_TWO(watch_gpio_data, GPIO_DATA)
WATCH_TWO(watch_gpio_dir, GPIO_DIR)
WATCH_TWO(watch_gpio_select, GPIO_SELECT)

static int watch_set_option(struct sock *socket, int option, void *argument,
                            unsigned int length)
{
    struct event *entry = (void *)0;
    if (option == AUTO_DIS_TX_SELECTOR)
        entry = enter(AUTO_DIS_TX_OPTION, option, length, CALLER);
    int result = ((set_option)original(AUTO_DIS_TX_OPTION))(socket, option, argument, length);
    leave(entry, result);
    return result;
}

static const address observers[OPERATIONS] = {
    (address)watch_auto_dis_tx, (address)watch_pon_mode,
    (address)watch_gpio_data, (address)watch_gpio_dir, (address)watch_gpio_select,
    (address)watch_set_option,
};

static address expected_target(enum operation op)
{
    return op == AUTO_DIS_TX_OPTION ? SET_HANDLER : hooks[op].target;
}

static int matches(u32 root)
{
    if (!root || !check_set_handler())
        return 0;
    for (u32 i = 0; i < AUTO_DIS_TX_OPTION; ++i)
        if (!check_wrapper(i) || read_slot(slot(i)) != hooks[i].target)
            return 0;
    return read_slot(SET_HANDLER_SLOT) == SET_HANDLER;
}

static int close_watch(u32 deadline)
{
    u32 i, flags, pending, conflicts = 0, root_changed;
    flags = irq_save();
    if (!running) {
        irq_restore(flags);
        return -22;
    }
    running = 0;
    stop_tick = jiffies;
    root_changed = check_root() != root_at_start;
    for (i = 0; i < OPERATIONS; ++i) {
        if (read_slot(slot(i)) == observers[i])
            write_slot(slot(i), expected_target(i));
        else
            conflicts |= 1u << i;
    }
    irq_restore(flags);

    for (i = 0; i < 10; ++i) {
        flags = irq_save();
        pending = inflight;
        irq_restore(flags);
        if (!pending)
            break;
        msleep(10);
    }
    flags = irq_save();
    sealed = 1;
    pending = inflight;
    irq_restore(flags);

    printk("<6>HG1START count=%u,%u,%u,%u,%u,%u saved=%u dropped=%u pending=%u conflicts=%x root_changed=%u deadline=%u ticks=%08x,%08x\n",
           counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], used, dropped,
           pending, conflicts, root_changed, deadline, start_tick, stop_tick);
    printk("<6>HG1START_CONTEXT entry=%u return=%u\n", unusual_entry, unusual_return);
    for (i = 0; i < used; ++i) {
        const struct event *entry = &events[i];
        printk("<6>HG1START_CALL n=%u op=%u arg=%u,%u caller=%08x order=%u,%u tick=%08x,%08x ret=%d\n",
               i + 1, entry->operation, entry->first, entry->second, entry->caller,
               entry->entered, entry->returned, entry->enter_tick, entry->return_tick,
               entry->result);
        if (entry->returned)
            printk("<6>HG1START_PAD n=%u data=%08x,%08x dir=%08x,%08x sel0=%08x,%08x sel1=%08x,%08x mode=%08x,%08x\n",
                   i + 1, entry->before.data, entry->after.data, entry->before.dir,
                   entry->after.dir, entry->before.select0, entry->after.select0,
                   entry->before.select1, entry->after.select1, entry->before.mode,
                   entry->after.mode);
    }
    printk("<6>HG1START_END\n");
    return root_changed || conflicts || pending || dropped || unusual_entry || unusual_return ? -5 : 0;
}

static int cutoff_worker(void *unused)
{
    (void)unused;
    for (;;) {
        u32 flags = irq_save();
        u32 finished = !running;
        u32 elapsed = jiffies - start_tick;
        irq_restore(flags);
        if (finished)
            return 0;
        if (elapsed >= WINDOW_TICKS) {
            int result = close_watch(1);
            if (result != -22)
                printk("<6>HG1START_CLOSE result=%d\n", result);
            return 0;
        }
        msleep(250);
    }
}

int hg1_startup_watch_init(void)
{
    struct task_struct *worker;
    u32 i, root, flags = irq_save();
    int ready = !started && matches(check_root());
    if (ready)
        started = 1;
    irq_restore(flags);
    if (!ready)
        return -19;

    worker = kthread_create(cutoff_worker, (void *)0, "hg1-start-watch");
    if (!worker || (address)worker >= (address)-4095)
        return -12;
    flags = irq_save();
    root = check_root();
    /* Creation sleeps. Recheck every contract before the first slot store. */
    ready = matches(root);
    if (ready) {
        root_at_start = root;
        start_tick = jiffies;
        running = 1;
        for (i = 0; i < OPERATIONS; ++i)
            write_slot(slot(i), observers[i]);
    }
    irq_restore(flags);
    wake_up_process(worker);
    /* The worker may still be executing module text after a refusal. */
    if (!ready) {
        printk("<6>HG1START_REFUSED mapper_changed\n");
        return 0;
    }
    printk("<6>HG1START_ARM tick=%08x hz=100 slots=%u limit=%u\n",
           start_tick, OPERATIONS, WINDOW_TICKS);
    return 0;
}

int hg1_startup_watch_close(void)
{
    return close_watch(0);
}
