/* SPDX-License-Identifier: GPL-2.0-only */
/* Synthetic ADC replies through the production byte map and cold sequencer. */
#include "hg1_optics_sequence.h"
#include <assert.h>
#include <stdio.h>

struct operation { char kind; unsigned reg, value; };
static struct {
    u8 reg[1024];
    u32 signals[20];
    unsigned sample, calls, fail_at, count;
    bool apply_failed_write;
    struct operation trace[1024];
    u64 elapsed;
} bus;
static struct hg1_optics_map map;
static struct hg1_seq_startup start;
static u8 parameters[1566];
static unsigned scenarios, injected;

static int record(char kind, unsigned reg, unsigned value)
{
    assert(bus.count < ARRAY_SIZE(bus.trace));
    bus.trace[bus.count++] = (struct operation){kind, reg, value};
    return ++bus.calls == bus.fail_at ? -EIO : 0;
}
static int read_byte(void *context, unsigned reg, u8 *value)
{
    (void)context;
    assert(reg < sizeof(bus.reg));
    u8 reply = bus.reg[reg];
    if (reg >= 0x30b && reg <= 0x30d) {
        assert(bus.sample < 20);
        reply = bus.signals[bus.sample] >> (8 * (0x30d - reg));
        if (reg == 0x30d) bus.sample++;
    }
    int ret = record('R', reg, reply);
    if (!ret) *value = reply;
    return ret;
}
static int write_byte(void *context, unsigned reg, u8 value)
{
    (void)context;
    assert(reg < sizeof(bus.reg));
    int ret = record('W', reg, value);
    if (!ret || bus.apply_failed_write) bus.reg[reg] = value;
    return ret;
}
static int delay(void *context, unsigned low, unsigned high)
{
    (void)context;
    assert(low == 10000 && high == 10000);
    int ret = record('D', low, high);
    if (!ret) bus.elapsed += high;
    return ret;
}
static void setup(unsigned fail, bool applied)
{
    memset(&bus, 0, sizeof(bus));
    bus.fail_at = fail;
    bus.apply_failed_write = applied;
    for (unsigned i = 0; i < 20; i++) bus.signals[i] = 4000;
    bus.reg[0x30e] = 0; bus.reg[0x30f] = 0x0f; bus.reg[0x310] = 0xa0;
    bus.reg[0x230] = 0x5a;
    bus.reg[0x24b] = 0xa3;
    bus.reg[0x24a] = 0x62;
    memset(parameters, 0, sizeof(parameters));
    parameters[512] = 133;
    parameters[264] = 0x9c; parameters[265] = 0x40;
    map = (struct hg1_optics_map){.bus = {&bus, read_byte, write_byte, delay}};
    start = (struct hg1_seq_startup){.map = &map, .apc_configured = true};
    scenarios++;
}
static unsigned calibration_trace(void)
{
    unsigned count = 0;
    for (unsigned i = 0; i < bus.count; i++) if (bus.trace[i].kind != 'D') count++;
    /* The stock helper does not contain the owner's saved-DAC bracket or
     * final 0x24a restoration. They surround, rather than alter, its trace. */
    return count - 5;
}
static void emit_trace(const char *name)
{
#ifndef HG1_VMPD_MIPS
    if (!getenv("HG1_VMPD_TRACE")) return;
    printf("CASE %s\n", name);
    for (unsigned i = 0; i < bus.count; i++) {
        struct operation *op = &bus.trace[i];
        if (op->kind != 'D') printf("TRACE %c %u %u\n", op->kind, op->reg, op->value);
    }
#else
    (void)name;
#endif
}
static void usable(u32 expected, unsigned empty)
{
    assert(!hg1_seq_vmpd_calibrate(&start, parameters, sizeof(parameters)));
    assert(start.vmpd_calibrated && start.vmpd_value == expected && !start.error && !map.error);
    assert(bus.sample == 20 && bus.elapsed == 200000);
    assert(bus.reg[0x230] == 0x5a && bus.reg[0x24b] == 0xab && (bus.reg[0x24a] & 2));
    assert(calibration_trace() == 364 - 5 * empty);
    unsigned calls = bus.calls;
    assert(hg1_seq_vmpd_calibrate(&start, parameters, sizeof(parameters)) == -EALREADY);
    assert(bus.calls == calls);
}
int main(void)
{
    setup(0, false); usable(1200, 0); emit_trace("all_valid");
    setup(0, false);
    for (unsigned i = 10; i < 20; i++) bus.signals[i] = i == 10 ? 0 : 8000;
    usable(1680, 1); emit_trace("one_empty");
    unsigned calls = bus.calls;
    setup(0, false);
    for (unsigned i = 0; i < 20; i++) bus.signals[i] = i ? 8000 : 0;
    usable(2280, 1); emit_trace("first_empty");
    for (unsigned i = 0; i < 20; i++) {
        setup(0, false); bus.signals[i] = 0; usable(1140, 1);
    }
    for (unsigned n = 1; n < 20; n++) {
        setup(0, false);
        for (unsigned i = 0; i < n; i++) bus.signals[i] = 0;
        usable(1200 * (20 - n) / 20, n);
    }
    setup(0, false);
    memset(bus.signals, 0, sizeof(bus.signals));
    assert(hg1_seq_vmpd_calibrate(&start, parameters, sizeof(parameters)) == -ENODATA);
    assert(!start.vmpd_calibrated && !start.vmpd_value && start.error == -ENODATA);
    assert(bus.sample == 20 && bus.reg[0x230] == 0x5a && bus.reg[0x24b] == 0xab);
    assert(calibration_trace() == 264);
    emit_trace("all_empty");
    unsigned stopped = bus.calls;
    assert(hg1_seq_vmpd_calibrate(&start, parameters, sizeof(parameters)) == -ENODATA);
    assert(stopped == bus.calls);
    /* An ADC/offset equality is a denominator fault, not an empty sample. */
    setup(0, false); bus.reg[0x315] = 0x0f; bus.reg[0x316] = 0xa0;
    assert(hg1_seq_vmpd_calibrate(&start, parameters, sizeof(parameters)) == -ERANGE);
    assert(!start.vmpd_calibrated && start.error == -ERANGE && bus.sample == 1);
    /* Every operation in the mixed trace can fail, even after a write was
     * applied. No later sample, cleanup transaction or caller retry is sent. */
    for (unsigned applied = 0; applied < 2; applied++) for (unsigned i = 1; i <= calls; i++) {
        setup(i, applied);
        for (unsigned j = 10; j < 20; j++) bus.signals[j] = j == 10 ? 0 : 8000;
        assert(hg1_seq_vmpd_calibrate(&start, parameters, sizeof(parameters)) == -EIO);
        assert(!start.vmpd_calibrated && start.error == -EIO && bus.calls == i);
        stopped = bus.calls;
        assert(hg1_seq_vmpd_calibrate(&start, parameters, sizeof(parameters)) == -EIO);
        assert(bus.calls == stopped);
        injected++;
    }
#ifndef HG1_VMPD_MIPS
    printf("VMPD scenarios: %u; injected operation failures: %u\n", scenarios, injected);
#else
    (void)scenarios; (void)injected;
#endif
    puts("Cold VMPD recovery: PASS; fixed 20-sample divisor, empty aggregate rejected, I/O errors stay terminal.");
    return 0;
}
