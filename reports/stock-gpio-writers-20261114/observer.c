/* SPDX-License-Identifier: MIT
 * Bounded SDK observation for the pinned, single-CPU original kernel.
 * Original operations run with the caller's interrupt state. Only trace
 * reservation and completion mask local interrupts. No peripheral writes.
 */
typedef unsigned int u32;
extern int printk(const char *, ...);
extern int init_module(void);
extern void msleep(unsigned int);
extern volatile u32 jiffies;
extern int hg1_gpio_arm(void);
extern int hg1_gpio_close(void);

#ifndef TRACE_CAPACITY
#define TRACE_CAPACITY 8192u
#endif

struct snapshot { u32 data, direction, select0, select1, io_mode; };
struct row {
    u32 call, enter, leave, phase, op, a, b, c, value, value_valid;
    u32 context, status, begin_tick, end_tick;
    int result;
    u32 done;
    struct snapshot before, after;
};
static struct row rows[TRACE_CAPACITY];
static u32 used, dropped, calls, order, active, sealed, inflight, phase;
static u32 started, returned, frozen, pending_at_seal;

#ifdef HG1_TRACE_HOST_TEST
static u32 trace_irq_save(void);
static void trace_irq_restore(u32);
static u32 trace_context(void);
static void snapshot(struct snapshot *);
#else
static u32 trace_irq_save(void)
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

static void trace_irq_restore(u32 flags)
{
    u32 current, enabled;
    __asm__ volatile(
        ".set push\n.set noreorder\n"
        "mfc0 %0, $12\n nop\n"
        "andi %1, %2, 1\n ori %0, %0, 31\n xori %0, %0, 31\n"
        "or %0, %0, %1\n mtc0 %0, $12\n nop\n nop\n nop\n.set pop\n"
        : "=&r"(current), "=&r"(enabled) : "r"(flags) : "memory");
}

static u32 trace_context(void)
{
    u32 context;
    __asm__ volatile("move %0, $28" : "=r"(context));
    return context; /* Opaque thread-info address, not an IRQ identity. */
}

static void snapshot(struct snapshot *s)
{
    s->data = *(volatile u32 *)0xb800330c;
    s->direction = *(volatile u32 *)0xb8003308;
    s->select0 = *(volatile u32 *)0xbb000048;
    s->select1 = *(volatile u32 *)0xbb00004c;
    s->io_mode = *(volatile u32 *)0xbb023018;
}
#endif

static struct row *begin(u32 op, u32 a, u32 b, u32 c, u32 value, u32 valid)
{
    struct row *r = (void *)0;
    u32 flags = trace_irq_save();
    if (!active)
        goto out;
    ++calls;
    if (used == TRACE_CAPACITY) {
        ++dropped;
        goto out;
    }
    r = &rows[used++];
    r->call = calls; r->enter = ++order; r->phase = phase;
    r->op = op; r->a = a; r->b = b; r->c = c;
    r->value = value; r->value_valid = valid;
    r->context = trace_context(); r->status = flags;
    r->begin_tick = jiffies;
    snapshot(&r->before);
    ++inflight;
out:
    trace_irq_restore(flags);
    return r;
}

static void end(struct row *r, int result, const u32 *output)
{
    u32 flags;
    if (!r)
        return;
    flags = trace_irq_save();
    if (!sealed) {
        snapshot(&r->after);
        r->end_tick = jiffies;
        r->result = result;
        if (output && !result) {
            r->value = *output;
            r->value_valid = 1;
        }
        r->leave = ++order;
        r->done = 1;
        --inflight;
    }
    trace_irq_restore(flags);
}

extern int rtk_i2c_read(u32, u32, u32, u32 *);
extern int rtk_i2c_write(u32, u32, u32, u32);
int hg1_trace_i2c_read(u32 port, u32 dev, u32 reg, u32 *value)
{
    struct row *r = begin(1, port, dev, reg, 0, 0);
    int ret = rtk_i2c_read(port, dev, reg, value);
    end(r, ret, value);
    return ret;
}
int hg1_trace_i2c_write(u32 port, u32 dev, u32 reg, u32 value)
{
    struct row *r = begin(2, port, dev, reg, value, 1);
    int ret = rtk_i2c_write(port, dev, reg, value);
    end(r, ret, (void *)0);
    return ret;
}

#define SETTER(prefix, name, operation) \
extern int prefix##name(u32, u32); \
int hg1_trace_##name(u32 a, u32 value) \
{ \
    struct row *r = begin(operation, a, value, 0, value, 1); \
    int ret = prefix##name(a, value); \
    end(r, ret, (void *)0); \
    return ret; \
}
#define GETTER(prefix, name, operation) \
extern int prefix##name(u32, u32 *); \
int hg1_trace_##name(u32 a, u32 *value) \
{ \
    struct row *r = begin(operation, a, 0, 0, 0, 0); \
    int ret = prefix##name(a, value); \
    end(r, ret, value); \
    return ret; \
}
#define SINGLE(prefix, name, operation) \
extern int prefix##name(u32); \
int hg1_trace_##name(u32 a) \
{ \
    struct row *r = begin(operation, a, 0, 0, 0, 0); \
    int ret = prefix##name(a); \
    end(r, ret, (void *)0); \
    return ret; \
}
SETTER(rtk_, gpio_databit_set, 3)
SETTER(rtk_, gpio_mode_set, 4)
SETTER(rtk_, gpio_state_set, 5)
SETTER(rtk_, gpio_intr_set, 6)
SINGLE(rtk_, i2c_init, 7)
SETTER(rtk_, i2c_enable_set, 8)
GETTER(rtk_, i2c_enable_get, 9)
SETTER(rtk_, i2c_width_set, 10)
GETTER(rtk_, i2c_width_get, 11)
SETTER(rtk_, i2c_clock_set, 12)
GETTER(rtk_, i2c_clock_get, 13)
extern int rtk_irq_gpioISR_register(u32, void (*)(void));
int hg1_trace_irq_gpioISR_register(u32 pin, void (*callback)(void))
{
    struct row *r = begin(14, pin, (u32)(unsigned long)callback, 0, 0, 0);
    int ret = rtk_irq_gpioISR_register(pin, callback);
    end(r, ret, (void *)0);
    return ret;
}
SINGLE(rtk_, irq_gpioISR_unregister, 15)
GETTER(ioal_, mem32_read, 16)
SETTER(ioal_, mem32_write, 17)

static void close_window(void)
{
    u32 flags, pending, i;
    flags = trace_irq_save();
    active = 0;
    frozen = jiffies;
    trace_irq_restore(flags);
    /* A call reserved before the cutoff may still be sleeping in the SDK.
     * Allow bounded completion, then seal even if it remains incomplete. */
    for (i = 0; i < 10; i++) {
        flags = trace_irq_save();
        pending = inflight;
        trace_irq_restore(flags);
        if (!pending)
            break;
        msleep(10);
    }
    flags = trace_irq_save();
    sealed = 1;
    pending_at_seal = inflight;
    trace_irq_restore(flags);
}

int hg1_trace_init(void)
{
    struct snapshot initial, final;
    u32 flags, i, complete = 0;
    int ret, gpio_result;
    ret = hg1_gpio_arm();
    if (ret)
        return ret; /* Do not initialize optics without the checked capture. */
    flags = trace_irq_save();
    snapshot(&initial);
    started = jiffies;
    active = 1;
    trace_irq_restore(flags);
    ret = init_module();
    flags = trace_irq_save();
    returned = jiffies;
    phase = 1;
    trace_irq_restore(flags);
    if (!ret)
        msleep(1000);
    close_window();
    gpio_result = hg1_gpio_close();
    flags = trace_irq_save();
    snapshot(&final);
    trace_irq_restore(flags);
    for (i = 0; i < used; i++)
        complete += !!rows[i].done;
    printk("<6>HG1WINDOW result=%d calls=%u reserved=%u complete=%u dropped=%u pending=%u start=%08x returned=%08x cutoff=%08x hz=100\n",
           ret, calls, used, complete, dropped, pending_at_seal, started, returned, frozen);
    printk("<6>HG1WINDOW pads data=%08x/%08x dir=%08x/%08x select0=%08x/%08x select1=%08x/%08x io_mode=%08x/%08x\n",
           initial.data, final.data, initial.direction, final.direction,
           initial.select0, final.select0, initial.select1, final.select1,
           initial.io_mode, final.io_mode);
    for (i = 0; i < used; i++) {
        const struct row *r = &rows[i];
        if (!r->done) {
            printk("<6>HG1WINDOW incomplete n=%u enter=%u op=%u phase=%u\n",
                   r->call, r->enter, r->op, r->phase);
            continue;
        }
        printk("<6>HG1WINDOW n=%u enter=%u leave=%u phase=%u op=%u a=%x b=%x c=%x value=%x valid=%u ret=%d ctx=%08x sr=%08x tick=%08x/%08x data=%08x/%08x dir=%08x/%08x select0=%08x/%08x select1=%08x/%08x io_mode=%08x/%08x\n",
               r->call, r->enter, r->leave, r->phase, r->op, r->a, r->b, r->c,
               r->value, r->value_valid, r->result, r->context, r->status,
               r->begin_tick, r->end_tick, r->before.data, r->after.data,
               r->before.direction, r->after.direction, r->before.select0,
               r->after.select0, r->before.select1, r->after.select1,
               r->before.io_mode, r->after.io_mode);
    }
    printk("<6>HG1WINDOW_END\n");
    printk("<6>HG1WINDOW gpio_close=%d\n", gpio_result);
    return ret;
}
