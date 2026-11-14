#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#define HG1_MAPPER_HOST_TEST 1
#define MAPPER_CAPACITY 4u
#include "mapper.c"

volatile u32 jiffies;
static u32 cpu_status, irq_depth, expected_status, mock_root, mock_mapper;
static u32 snapshot_value, writes, calls_forwarded, last_pin, last_value;
static u32 log_lines, waits, bad_text, root_dereferences;
static int result_code, nested, completion_mode;
static gpio_fn mock_slots[3];
static struct gpio_row *delayed;

static u32 irq_save(void)
{
    u32 old = cpu_status;
    assert(!irq_depth);
    ++irq_depth;
    cpu_status &= ~31u;
    return old;
}
static void irq_restore(u32 old)
{
    assert(irq_depth == 1);
    --irq_depth;
    cpu_status = (cpu_status & ~31u) | (old & 1u);
}
static u32 context(void) { return 0x81330000; }
static void pads(struct pad_snapshot *s)
{
    assert(irq_depth == 1);
    s->data = snapshot_value; s->direction = snapshot_value + 1;
    s->select0 = snapshot_value + 2; s->select1 = snapshot_value + 3;
    s->io_mode = snapshot_value + 4;
}
static u32 word_at(u32 address)
{
    u32 i, j;
    const u32 code[10] = {
        0x3c028096, 0x8c420ae0, 0x8c420004, 0, 0x17200003,
        0x24020012, 0x03e00008, 0, 0x03200008, 0
    };
    assert(irq_depth == 1);
    if (address == 0x80960ae0)
        return mock_root;
    if (address == mock_root + 4) {
        ++root_dereferences;
        return mock_mapper;
    }
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 10; ++j)
            if (address == wrappers[i] + 4 * j) {
                u32 value = j == 3 ? (0x8c590000 | offsets[i]) : code[j];
                return address == bad_text ? value ^ 1u : value;
            }
    assert(!"Unexpected memory read");
    return 0;
}
static gpio_fn slot_at(u32 address)
{
    u32 i;
    assert(irq_depth == 1);
    for (i = 0; i < 3; ++i)
        if (slots[i] == address)
            return mock_slots[i];
    assert(!"Unexpected slot read");
    return NULL;
}
static void set_slot(u32 address, gpio_fn fn)
{
    u32 i;
    assert(irq_depth == 1);
    for (i = 0; i < 3; ++i)
        if (slots[i] == address) {
            mock_slots[i] = fn;
            ++writes;
            return;
        }
    assert(!"Unexpected pointer write");
}
static int real_operation(u32 pin, u32 value)
{
    assert(!irq_depth && cpu_status == expected_status);
    last_pin = pin; last_value = value;
    ++calls_forwarded; ++jiffies; snapshot_value += 10;
    if (nested) {
        nested = 0;
        assert(observe_direction(13, 1) == result_code);
    }
    return result_code;
}
static int data_operation(u32 p, u32 v) { return real_operation(p, v); }
static int direction_operation(u32 p, u32 v) { return real_operation(p, v); }
static int enable_operation(u32 p, u32 v) { return real_operation(p, v); }
static int foreign_operation(u32 p, u32 v) { (void)p; (void)v; return 42; }
static gpio_fn original(u32 index)
{
    gpio_fn functions[3] = { data_operation, direction_operation, enable_operation };
    assert(index < 3);
    return functions[index];
}
int printk(const char *format, ...)
{
    (void)format;
    assert(!irq_depth && !active);
    if (ever_armed)
        assert(sealed);
    ++log_lines;
    return 0;
}
void msleep(unsigned int ms)
{
    assert(ms == 10 && !irq_depth && !active && !sealed && inflight == 1);
    assert(mock_slots[0] == original(0) && mock_slots[1] == original(1));
    assert(mock_slots[2] == original(2));
    ++waits;
    jiffies += 2;
    if (completion_mode == 1)
        leave(delayed, -11);
}
static void reset(void)
{
    u32 i;
    memset(gpio_rows, 0, sizeof(gpio_rows));
    used = calls = dropped = order = active = sealed = inflight = ever_armed = 0;
    started = cutoff = pending_at_seal = conflicts = 0;
    irq_depth = snapshot_value = writes = calls_forwarded = 0;
    last_pin = last_value = log_lines = waits = bad_text = root_dereferences = 0;
    result_code = nested = completion_mode = 0;
    cpu_status = expected_status = 0x0040aa01;
    mock_root = 0x81300000; mock_mapper = 0x80922920;
    delayed = NULL; jiffies = 1;
    for (i = 0; i < 3; ++i)
        mock_slots[i] = original(i);
}
static void check_restored(void)
{
    u32 i;
    assert(!active && sealed && !conflicts && !irq_depth);
    for (i = 0; i < 3; ++i)
        assert(mock_slots[i] == original(i));
    assert(writes == 6 && cpu_status == expected_status);
}
int main(void)
{
    u32 i, j, old_writes;
    const u32 bad_roots[] = { 0, 0x7ffffffc, 0x80000001, 0x81fffffc, 0xa1300000 };
    struct gpio_row saved[MAPPER_CAPACITY];
    gpio_fn stale;
    reset();
    assert(hg1_mapper_module_init() == 0 && !writes && !active && log_lines == 1);
    assert(hg1_gpio_close() == -22 && !writes);
    for (i = 0; i < 3; ++i) {
        for (j = 0; j < 10; ++j) {
            reset(); bad_text = wrappers[i] + j * 4;
            assert(hg1_mapper_module_init() == -19 && !writes && !log_lines);
            assert(hg1_gpio_arm() == -19 && !writes && !ever_armed);
        }
        reset(); mock_slots[i] = foreign_operation;
        assert(hg1_gpio_arm() == -19 && !writes && !active && !ever_armed);
        assert(mock_slots[i] == foreign_operation);
    }
    for (i = 0; i < sizeof(bad_roots) / sizeof(bad_roots[0]); ++i) {
        reset(); mock_root = bad_roots[i];
        assert(hg1_gpio_arm() == -19 && !writes && !root_dereferences);
    }
    reset(); mock_mapper ^= 4;
    assert(hg1_gpio_arm() == -19 && !writes && root_dereferences == 1);
    for (i = 0; i < 3; ++i) {
        reset(); result_code = -7;
        assert(hg1_gpio_arm() == 0 && writes == 3 && active);
        assert(mock_slots[i](37, 0xdead) == -7);
        assert(last_pin == 37 && last_value == 0xdead && calls_forwarded == 1);
        assert(used == 1 && gpio_rows[0].op == i + 3 && gpio_rows[0].result == -7);
        assert(gpio_rows[0].caller && gpio_rows[0].context == 0x81330000);
        assert(gpio_rows[0].before.io_mode == 4 && gpio_rows[0].after.io_mode == 14);
        assert(gpio_rows[0].status == expected_status && !inflight);
        assert(hg1_gpio_close() == 0); check_restored();
    }
    reset(); nested = 1;
    assert(hg1_gpio_arm() == 0 && observe_data(0, 0) == 0);
    assert(used == 2 && gpio_rows[0].enter == 1 && gpio_rows[1].enter == 2);
    assert(gpio_rows[1].leave == 3 && gpio_rows[0].leave == 4 && !inflight);
    assert(hg1_gpio_close() == 0); check_restored();
    reset(); cpu_status &= ~1u; expected_status = cpu_status;
    assert(hg1_gpio_arm() == 0 && observe_enable(13, 1) == 0);
    assert(!irq_depth && !(gpio_rows[0].status & 1));
    assert(hg1_gpio_close() == 0); check_restored();
    reset(); assert(hg1_gpio_arm() == 0);
    for (i = 0; i < MAPPER_CAPACITY + 3; ++i)
        assert(observe_data(i, 1) == 0);
    assert(used == MAPPER_CAPACITY && dropped == 3 && calls_forwarded == calls);
    assert(hg1_gpio_close() == 0); check_restored();
    for (i = 1; i < 3; ++i) {
        reset(); completion_mode = (int)i; jiffies = 0xfffffffe;
        assert(hg1_gpio_arm() == 0);
        delayed = enter(3, 0, 0, 0x801765fc);
        assert(hg1_gpio_close() == 0); check_restored();
        if (i == 1)
            assert(waits == 1 && !pending_at_seal && gpio_rows[0].done);
        else {
            assert(waits == 10 && pending_at_seal == 1 && !gpio_rows[0].done);
            memcpy(saved, gpio_rows, sizeof(saved));
            leave(delayed, 0);
            assert(!memcmp(saved, gpio_rows, sizeof(saved)));
        }
        assert(jiffies < started); /* Wrap is retained, not misclassified. */
    }
    for (i = 0; i < 3; ++i) {
        reset(); assert(hg1_gpio_arm() == 0);
        mock_slots[i] = foreign_operation;
        assert(hg1_gpio_close() == -16 && conflicts == (1u << i));
        assert(mock_slots[i] == foreign_operation && writes == 5);
    }
    reset(); assert(hg1_gpio_arm() == 0);
    stale = mock_slots[0];
    assert(hg1_gpio_arm() == -16 && writes == 3);
    assert(hg1_gpio_close() == 0); check_restored();
    memcpy(saved, gpio_rows, sizeof(saved));
    old_writes = writes;
    assert(stale(0, 0) == 0 && calls_forwarded == 1 && !used);
    assert(!memcmp(saved, gpio_rows, sizeof(saved)));
    assert(hg1_gpio_close() == -22 && hg1_gpio_arm() == -16 && writes == old_writes);
    puts("PASS: exact-contract rejection, all-or-nothing arm, three forwarding paths, nested calls, IRQ state, overflow, restore, cutoff, late entry/completion, foreign ownership and tick wrap");
    return 0;
}
