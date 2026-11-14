/* SPDX-License-Identifier: MIT
 * Temporary GPIO mapper observation for one pinned, single-CPU stock kernel.
 * The companion remains loaded until reboot, including after capture closes.
 * Only the three checked RAM function pointers are changed. Peripheral
 * operations are forwarded to the original DAL with the caller's IRQ state.
 */
typedef unsigned int u32;
typedef int (*gpio_fn)(u32, u32);
extern int printk(const char *, ...);
extern void msleep(unsigned int);
extern volatile u32 jiffies;

#ifndef MAPPER_CAPACITY
#define MAPPER_CAPACITY 1024u
#endif

struct pad_snapshot { u32 data, direction, select0, select1, io_mode; };
struct gpio_row {
    u32 call, enter, leave, op, pin, value, caller, context, status;
    u32 begin_tick, end_tick, done;
    int result;
    struct pad_snapshot before, after;
};
static struct gpio_row gpio_rows[MAPPER_CAPACITY];
static u32 used, calls, dropped, order, active, sealed, inflight, ever_armed;
static u32 started, cutoff, pending_at_seal, conflicts;
static const u32 slots[3] = { 0x8092370c, 0x80923700, 0x809236f8 };
static const u32 wrappers[3] = { 0x8015e008, 0x8015df90, 0x8015df40 };
static const u32 offsets[3] = { 0xdec, 0xde0, 0xdd8 };

#ifdef HG1_MAPPER_HOST_TEST
static u32 irq_save(void);
static void irq_restore(u32);
static u32 context(void);
static void pads(struct pad_snapshot *);
static u32 word_at(u32);
static gpio_fn slot_at(u32);
static void set_slot(u32, gpio_fn);
static gpio_fn original(u32);
#else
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
static u32 context(void)
{
    u32 value;
    __asm__ volatile("move %0, $28" : "=r"(value));
    return value;
}
static u32 word_at(u32 address) { return *(volatile u32 *)address; }
static gpio_fn slot_at(u32 address) { return *(gpio_fn volatile *)address; }
static void set_slot(u32 address, gpio_fn fn) { *(gpio_fn volatile *)address = fn; }
static gpio_fn original(u32 index)
{
    const u32 addresses[3] = { 0x80146de4, 0x80146eb0, 0x80146fec };
    return (gpio_fn)addresses[index];
}
static void pads(struct pad_snapshot *s)
{
    s->data = word_at(0xb800330c);
    s->direction = word_at(0xb8003308);
    s->select0 = word_at(0xbb000048);
    s->select1 = word_at(0xbb00004c);
    s->io_mode = word_at(0xbb023018);
}
#endif

/* Check the actual RTK tail-jump wrappers, not merely the kernel version. */
static int kernel_matches(void)
{
    u32 i, j;
    const u32 code[10] = {
        0x3c028096, 0x8c420ae0, 0x8c420004, 0, 0x17200003,
        0x24020012, 0x03e00008, 0, 0x03200008, 0
    };
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 10; ++j)
            if (word_at(wrappers[i] + 4 * j) !=
                (j == 3 ? 0x8c590000 | offsets[i] : code[j]))
                return 0;
    return 1;
}

static int mapper_matches(void)
{
    u32 root = word_at(0x80960ae0), i;
    /* The root is allocated in KSEG0 RAM. Validate before dereferencing it. */
    if ((root & 3) || root < 0x80000000 || root > 0x81fffff8)
        return 0;
    if (word_at(root + 4) != 0x80922920)
        return 0;
    for (i = 0; i < 3; ++i)
        if (slot_at(slots[i]) != original(i))
            return 0;
    return 1;
}

static struct gpio_row *enter(u32 op, u32 pin, u32 value, u32 caller)
{
    struct gpio_row *r = (void *)0;
    u32 flags = irq_save();
    if (!active)
        goto out;
    ++calls;
    if (used == MAPPER_CAPACITY) {
        ++dropped;
        goto out;
    }
    r = &gpio_rows[used++];
    r->call = calls; r->enter = ++order;
    r->op = op; r->pin = pin; r->value = value; r->caller = caller;
    r->context = context(); r->status = flags; r->begin_tick = jiffies;
    pads(&r->before);
    ++inflight;
out:
    irq_restore(flags);
    return r;
}

static void leave(struct gpio_row *r, int result)
{
    u32 flags;
    if (!r)
        return;
    flags = irq_save();
    if (!sealed) {
        pads(&r->after);
        r->result = result; r->end_tick = jiffies;
        r->leave = ++order; r->done = 1;
        --inflight;
    }
    irq_restore(flags);
}

#define FORWARD(name, index) \
static int name(u32 pin, u32 value) \
{ \
    struct gpio_row *r = enter(index + 3, pin, value, \
        (u32)(unsigned long)__builtin_return_address(0)); \
    int result = original(index)(pin, value); \
    leave(r, result); \
    return result; \
}
FORWARD(observe_data, 0)
FORWARD(observe_direction, 1)
FORWARD(observe_enable, 2)
static gpio_fn observers[3] = { observe_data, observe_direction, observe_enable };

int hg1_gpio_arm(void)
{
    u32 flags = irq_save(), i;
    int result = -19;
    if (ever_armed) {
        result = -16;
        goto out;
    }
    if (!kernel_matches() || !mapper_matches())
        goto out;
    /* All checks precede the first mutation. IRQs stay masked across the
     * three aligned pointer stores on the pinned single-CPU system. */
    ever_armed = active = 1;
    started = jiffies;
    for (i = 0; i < 3; ++i)
        set_slot(slots[i], observers[i]);
    result = 0;
out:
    irq_restore(flags);
    return result;
}

int hg1_gpio_close(void)
{
    u32 flags = irq_save(), i, pending, complete = 0;
    if (!active) {
        irq_restore(flags);
        return -22;
    }
    active = 0;
    cutoff = jiffies;
    for (i = 0; i < 3; ++i) {
        if (slot_at(slots[i]) == observers[i])
            set_slot(slots[i], original(i));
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
    pending_at_seal = inflight;
    irq_restore(flags);
    for (i = 0; i < used; ++i)
        complete += !!gpio_rows[i].done;
    printk("<6>HG1GPIO calls=%u reserved=%u complete=%u dropped=%u pending=%u conflicts=%x start=%08x cutoff=%08x hz=100\n",
        calls, used, complete, dropped, pending_at_seal, conflicts, started, cutoff);
    for (i = 0; i < used; ++i) {
        const struct gpio_row *r = &gpio_rows[i];
        if (!r->done) {
            printk("<6>HG1GPIO incomplete n=%u enter=%u op=%u caller=%08x\n",
                r->call, r->enter, r->op, r->caller);
            continue;
        }
        printk("<6>HG1GPIO n=%u enter=%u leave=%u op=%u pin=%u value=%u caller=%08x ctx=%08x sr=%08x ret=%d tick=%08x/%08x data=%08x/%08x dir=%08x/%08x select0=%08x/%08x select1=%08x/%08x io_mode=%08x/%08x\n",
            r->call, r->enter, r->leave, r->op, r->pin, r->value, r->caller,
            r->context, r->status, r->result, r->begin_tick, r->end_tick,
            r->before.data, r->after.data, r->before.direction, r->after.direction,
            r->before.select0, r->after.select0, r->before.select1, r->after.select1,
            r->before.io_mode, r->after.io_mode);
    }
    printk("<6>HG1GPIO_END\n");
    return conflicts ? -16 : 0;
}

int hg1_mapper_module_init(void)
{
    u32 flags = irq_save();
    int matched = kernel_matches() && mapper_matches();
    irq_restore(flags);
    if (!matched)
        return -19;
    printk("<6>HG1GPIO companion ready; unarmed; reboot required to remove\n");
    return 0;
}
