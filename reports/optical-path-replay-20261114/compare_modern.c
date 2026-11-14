/* SPDX-License-Identifier: GPL-2.0-only */
/* Compare one production DDMI cycle with a private captured bus sequence.
 * All callbacks consume stdin records. No device or filesystem is opened. */
#include <assert.h>
#include <stdio.h>
#include "hg1_optics_sequence.h"
#ifdef NDEBUG
#error "Assertions must remain enabled for the comparison harness"
#endif

#define EVENTS 255
struct bus {
    unsigned char events[EVENTS][4];
    unsigned next, delays;
    uint64_t elapsed;
};

static unsigned char *consume(struct bus *b, unsigned operation, unsigned reg)
{
    assert(b->next < EVENTS);
    unsigned char *e = b->events[b->next++];
    if (e[0] != operation || (((unsigned)e[1] << 8) | e[2]) != reg)
        fprintf(stderr, "Operation/address mismatch at event %u\n", b->next - 1);
    assert(e[0] == operation && (((unsigned)e[1] << 8) | e[2]) == reg);
    return e;
}

static int read_byte(void *context, unsigned reg, uint8_t *value)
{
    *value = consume(context, 1, reg)[3];
    return 0;
}

static int write_byte(void *context, unsigned reg, uint8_t value)
{
    struct bus *b = context;
    unsigned char expected = consume(b, 2, reg)[3];
    if (expected != value)
        fprintf(stderr, "Write-value mismatch at event %u, register 0x%x; values omitted\n",
                b->next - 1, reg);
    assert(expected == value);
    return 0;
}

static int delay_us(void *context, unsigned low, unsigned high)
{
    struct bus *b = context;
    assert(low == 10000 && high == 10000);
    b->elapsed += low;
    b->delays++;
    return 0;
}

static uint64_t time_us(void *context)
{
    return ((struct bus *)context)->elapsed;
}

int main(void)
{
    uint8_t parameters[1566], encoded[4];
    struct bus bus = {0};
    assert(fread(parameters, 1, sizeof(parameters), stdin) == sizeof(parameters));
    assert(fread(encoded, 1, sizeof(encoded), stdin) == sizeof(encoded));
    assert(fread(bus.events, 1, sizeof(bus.events), stdin) == sizeof(bus.events));
    assert(getchar() == EOF);
    struct hg1_optics_map map = {.bus = {
        .context = &bus, .read = read_byte, .write = write_byte,
        .delay_us = delay_us, .time_us = time_us,
    }};
    struct hg1_seq_startup start = {
        .map = &map, .apc_configured = true, .fsu_pending = true,
        .vmpd_calibrated = true, .cold_started = true, .cold_configured = true,
        .post_cold_configured = true,
        .vmpd_value = ((uint32_t)encoded[0] << 24) | ((uint32_t)encoded[1] << 16) |
                      ((uint32_t)encoded[2] << 8) | encoded[3],
    };
    struct hg1_seq_ddmi_result sample = {0};
    int result = hg1_seq_ddmi_cycle(&start, parameters, sizeof(parameters), &sample);
    if (result)
        fprintf(stderr, "Modern cycle returned %d after %u events\n", result, bus.next);
    assert(!result);
    assert(bus.next == EVENTS && !start.error && !map.error && start.fsu_pending);
    assert(sample.channels == 29 && start.ddmi_phase == 1);
    printf("{\"matched_operations\":%u,\"delay_calls\":%u,"
           "\"requested_delay_us\":%llu,\"valid_channels\":%u,"
           "\"fsu_pending\":true,\"hardware_access\":false}\n",
           bus.next, bus.delays, (unsigned long long)bus.elapsed, sample.channels);
    return 0;
}
