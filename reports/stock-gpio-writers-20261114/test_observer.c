#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#define HG1_TRACE_HOST_TEST 1
#define TRACE_CAPACITY 4u
#include "observer.c"

volatile u32 jiffies;
static u32 cpu_status, irq_depth, snapshot_value, sdk_count;
static u32 last_args[4], mock_context;
static int sdk_result, nested, initializer_result, sleep_mode;
static u32 long_sleeps, short_sleeps, output_lines;
static struct row *delayed;
static int arm_result;
static u32 arm_calls, close_calls, initializer_calls;

int hg1_gpio_arm(void) { ++arm_calls; return arm_result; }
int hg1_gpio_close(void)
{
    assert(sealed && !active && !irq_depth);
    ++close_calls;
    return 0;
}

static u32 trace_irq_save(void)
{
    u32 old = cpu_status;
    assert(irq_depth == 0);
    ++irq_depth;
    cpu_status &= ~31u;
    return old;
}
static void trace_irq_restore(u32 old)
{
    assert(irq_depth == 1);
    --irq_depth;
    cpu_status = (cpu_status & ~31u) | (old & 1u);
}
static u32 trace_context(void) { return mock_context; }
static void snapshot(struct snapshot *s)
{
    assert(irq_depth == 1);
    s->data = snapshot_value;
    s->direction = snapshot_value + 1;
    s->select0 = snapshot_value + 2;
    s->select1 = snapshot_value + 3;
    s->io_mode = snapshot_value + 4;
}
static int sdk(u32 a, u32 b, u32 c, u32 d)
{
    assert(irq_depth == 0); /* No tracer lock crosses a real SDK call. */
    last_args[0] = a; last_args[1] = b; last_args[2] = c; last_args[3] = d;
    ++sdk_count;
    snapshot_value += 10;
    ++jiffies;
    return sdk_result;
}
int rtk_i2c_read(u32 a, u32 b, u32 c, u32 *v)
{
    int ret = sdk(a, b, c, 0);
    if (nested) {
        nested = 0;
        assert(hg1_trace_gpio_databit_set(13, 1) == ret);
    }
    if (!ret && v) *v = 0xa5;
    return ret;
}
int rtk_i2c_write(u32 a, u32 b, u32 c, u32 v) { return sdk(a, b, c, v); }
#define MOCK_SET(prefix, name) int prefix##name(u32 a, u32 b) { return sdk(a, b, 0, 0); }
#define MOCK_GET(prefix, name) int prefix##name(u32 a, u32 *b) { int r = sdk(a, 0, 0, 0); if (!r && b) *b = 0x5a; return r; }
#define MOCK_ONE(prefix, name) int prefix##name(u32 a) { return sdk(a, 0, 0, 0); }
MOCK_SET(rtk_, gpio_databit_set)
MOCK_SET(rtk_, gpio_mode_set)
MOCK_SET(rtk_, gpio_state_set)
MOCK_SET(rtk_, gpio_intr_set)
MOCK_ONE(rtk_, i2c_init)
MOCK_SET(rtk_, i2c_enable_set)
MOCK_GET(rtk_, i2c_enable_get)
MOCK_SET(rtk_, i2c_width_set)
MOCK_GET(rtk_, i2c_width_get)
MOCK_SET(rtk_, i2c_clock_set)
MOCK_GET(rtk_, i2c_clock_get)
int rtk_irq_gpioISR_register(u32 a, void (*f)(void)) { return sdk(a, (u32)(unsigned long)f, 0, 0); }
MOCK_ONE(rtk_, irq_gpioISR_unregister)
MOCK_GET(ioal_, mem32_read)
MOCK_SET(ioal_, mem32_write)
int printk(const char *format, ...)
{
    (void)format;
    assert(sealed && !active && !irq_depth);
    ++output_lines;
    return 0;
}
int init_module(void)
{
    ++initializer_calls;
    assert(active && !phase && !irq_depth);
    assert(hg1_trace_i2c_write(1, 0x54, 0x59, 0xff) == 0);
    return initializer_result;
}
void msleep(unsigned int ms)
{
    assert(!irq_depth && !sealed);
    if (ms == 1000) {
        assert(active && phase);
        ++long_sleeps;
        assert(hg1_trace_gpio_state_set(29, 0) == 0);
        if (sleep_mode)
            delayed = begin(1, 1, 0x55, 0x85, 0, 0);
    } else {
        assert(ms == 10 && !active && inflight == 1);
        ++short_sleeps;
        if (sleep_mode == 1) {
            u32 answer = 0xa0;
            end(delayed, 0, &answer);
        }
    }
    jiffies += ms / 10 + 1;
}
static void reset(void)
{
    memset(rows, 0, sizeof(rows));
    used = dropped = calls = order = active = sealed = inflight = phase = 0;
    started = returned = frozen = pending_at_seal = 0;
    cpu_status = 0x0040aa01; irq_depth = snapshot_value = sdk_count = 0;
    mock_context = 0x81230000; sdk_result = nested = initializer_result = sleep_mode = 0;
    long_sleeps = short_sleeps = output_lines = 0; delayed = NULL; jiffies = 1;
    arm_result = 0; arm_calls = close_calls = initializer_calls = 0;
}
static void check_last(u32 op, u32 a, u32 b)
{
    assert(sdk_count == 1 && used == 1 && calls == 1 && inflight == 0);
    assert(rows[0].op == op && rows[0].a == a && rows[0].b == b);
    assert(rows[0].done && rows[0].enter == 1 && rows[0].leave == 2);
    assert(rows[0].before.io_mode == 4 && rows[0].after.io_mode == 14);
    assert(rows[0].status == 0x0040aa01 && cpu_status == 0x0040aa01);
}
static void callback(void) {}
int main(void)
{
    u32 value, i;
    struct row saved[TRACE_CAPACITY];
    reset(); active = 1; nested = 1;
    assert(hg1_trace_i2c_read(1, 0x55, 0x85, &value) == 0 && value == 0xa5);
    assert(used == 2 && sdk_count == 2 && inflight == 0);
    assert(rows[0].enter == 1 && rows[1].enter == 2 && rows[1].leave == 3 && rows[0].leave == 4);
    assert(rows[0].value_valid && rows[0].value == 0xa5 && rows[1].op == 3);
    assert(rows[0].before.data == 0 && rows[0].after.data == 20);
    reset(); active = 1; sdk_result = -7; value = 0xdecafbad;
    assert(hg1_trace_i2c_read(1, 0x55, 0x85, &value) == -7 && value == 0xdecafbad);
    check_last(1, 1, 0x55);
    assert(!rows[0].value_valid && rows[0].result == -7);
    reset(); active = 1; sdk_result = -7;
    assert(hg1_trace_i2c_read(1, 0x55, 0x85, NULL) == -7 && !rows[0].value_valid);
    reset(); active = 1;
    assert(hg1_trace_i2c_write(1, 0x54, 0x59, 0xfe) == 0);
    check_last(2, 1, 0x54);
    assert(rows[0].c == 0x59 && rows[0].value == 0xfe && last_args[3] == 0xfe);
#define TEST_SET(name, op) reset(); active = 1; assert(hg1_trace_##name(7, 0x1234) == 0); check_last(op, 7, 0x1234); assert(last_args[0] == 7 && last_args[1] == 0x1234)
#define TEST_GET(name, op) reset(); active = 1; assert(hg1_trace_##name(7, &value) == 0 && value == 0x5a); check_last(op, 7, 0); assert(rows[0].value_valid && rows[0].value == 0x5a)
#define TEST_ONE(name, op) reset(); active = 1; assert(hg1_trace_##name(7) == 0); check_last(op, 7, 0); assert(last_args[0] == 7)
    TEST_SET(gpio_databit_set, 3); TEST_SET(gpio_mode_set, 4);
    TEST_SET(gpio_state_set, 5); TEST_SET(gpio_intr_set, 6);
    TEST_ONE(i2c_init, 7); TEST_SET(i2c_enable_set, 8);
    TEST_GET(i2c_enable_get, 9); TEST_SET(i2c_width_set, 10);
    TEST_GET(i2c_width_get, 11); TEST_SET(i2c_clock_set, 12);
    TEST_GET(i2c_clock_get, 13);
    reset(); active = 1;
    assert(hg1_trace_irq_gpioISR_register(29, callback) == 0);
    check_last(14, 29, (u32)(unsigned long)callback);
    TEST_ONE(irq_gpioISR_unregister, 15); TEST_GET(mem32_read, 16); TEST_SET(mem32_write, 17);
    reset(); active = 1;
    for (i = 0; i < TRACE_CAPACITY + 3; i++) assert(hg1_trace_gpio_mode_set(i, 1) == 0);
    assert(used == TRACE_CAPACITY && dropped == 3 && calls == TRACE_CAPACITY + 3);
    assert(sdk_count == calls && inflight == 0);
    reset(); cpu_status &= ~1u; active = 1;
    assert(hg1_trace_gpio_mode_set(0, 1) == 0);
    assert(!(rows[0].status & 1) && !(cpu_status & 1) && !irq_depth);
    reset();
    assert(hg1_trace_i2c_write(1, 2, 3, 4) == 0 && sdk_count == 1 && used == 0 && calls == 0);
    for (i = 0; i < 3; i++) {
        reset(); sleep_mode = (int)i; jiffies = 0xfffffffe;
        assert(hg1_trace_init() == 0 && sealed && !active && long_sleeps == 1);
        assert(arm_calls == 1 && close_calls == 1 && initializer_calls == 1);
        assert(rows[0].phase == 0 && rows[1].phase == 1 && output_lines >= 5);
        assert((u32)(frozen - returned) >= 101);
        if (i == 1) assert(short_sleeps == 1 && !pending_at_seal && rows[2].done);
        if (i == 2) {
            assert(short_sleeps == 10 && pending_at_seal == 1 && !rows[2].done);
            memcpy(saved, rows, sizeof(saved));
            end(delayed, 0, &value);
            assert(!memcmp(saved, rows, sizeof(saved)));
        }
    }
    reset(); initializer_result = -22;
    assert(hg1_trace_init() == -22 && !long_sleeps && sealed && used == 1);
    assert(arm_calls == 1 && close_calls == 1 && initializer_calls == 1);
    reset(); arm_result = -19;
    assert(hg1_trace_init() == -19 && arm_calls == 1 && !initializer_calls && !close_calls);
    assert(!active && !used && !long_sleeps && !output_lines);
    puts("PASS: 17 passthrough wrappers, IRQ state, cutoff, late completion, tick wrap, failed arm prevents initialization, successful and failed initializers close capture");
    return 0;
}
