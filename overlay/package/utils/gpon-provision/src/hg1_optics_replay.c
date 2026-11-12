/* SPDX-License-Identifier: GPL-2.0-only */
/* This translation unit implements ONLY a synthetic memory bus. No path,
 * device descriptor, ioctl, mmap, socket or physical-address operation exists. */
#include "hg1_optics_backend.h"
#include <errno.h>
#include <string.h>

struct memory_bus {
    uint8_t registers[1024];
    unsigned reads, writes, delays, inhibits, calls, fail_at;
    unsigned scenario;
    uint64_t elapsed;
};

static int event(struct memory_bus *m)
{
    m->calls++;
    return m->fail_at && m->calls == m->fail_at ? -EIO : 0;
}

static int memory_read(void *context, unsigned address, uint8_t *out)
{
    struct memory_bus *m = context;
    int err;
    if (address >= sizeof(m->registers) || !out) return -EINVAL;
    m->reads++;
    err = event(m);
    if (err) return err;
    *out = m->registers[address];
    return 0;
}

static int memory_write(void *context, unsigned address, uint8_t value)
{
    struct memory_bus *m = context;
    int err;
    if (address >= sizeof(m->registers)) return -EINVAL;
    m->writes++;
    err = event(m);
    /* Scenario 4 models a write which changed hardware before bus error. */
    if (!err || (m->scenario & 4)) m->registers[address] = value;
    return err;
}

static int memory_delay(void *context, unsigned low, unsigned high)
{
    struct memory_bus *m = context;
    int err;
    if (!low || low > high || high > 5000000) return -EINVAL;
    m->delays++;
    err = event(m);
    if (err) return err;
    m->elapsed += high;
    return 0;
}

static uint64_t memory_time(void *context)
{ return ((struct memory_bus *)context)->elapsed; }

static int memory_inhibit(void *context)
{
    struct memory_bus *m = context;
    m->inhibits++;
    return event(m);
}

static void put24(struct memory_bus *m, unsigned reg, uint32_t value)
{
    m->registers[reg] = (uint8_t)(value >> 16);
    m->registers[reg + 1] = (uint8_t)(value >> 8);
    m->registers[reg + 2] = (uint8_t)value;
}

static void memory_setup(struct memory_bus *m, unsigned fail_at, unsigned scenario)
{
    memset(m, 0, sizeof(*m));
    m->fail_at = fail_at; m->scenario = scenario;
    /* Deliberately synthetic chip identity/status/ADC data. These are not
     * copied from any unit and are never usable as production calibration. */
    m->registers[0x390] = 0x82;
    m->registers[0x391] = 0x90;
    m->registers[0x394] = (scenario & 2) ? 0 : 1;
    m->registers[0x383] = (scenario & 1) ? 0 : 0xc0;
    m->registers[0x301] = 0x80;
    m->registers[0x382] = 4;
    m->registers[0x302] = 150;
    m->registers[0x31d] = 0x3c;
    m->registers[0x320] = 64;
    m->registers[0x321] = 128;
    put24(m, 0x305, 2000000);
    put24(m, 0x308, 3300000);
    put24(m, 0x30b, 3000000);
    put24(m, 0x30e, 2000000);
    put24(m, 0x314, 1000000);
    put24(m, 0x3b3, 3500000);
}

static int replay(const uint8_t *data, size_t size, unsigned mode,
                  unsigned fail_at, unsigned scenario,
                  struct hg1_optics_replay_summary *out, unsigned *stopped)
{
    struct memory_bus memory;
    struct hg1_optics_backend *backend = NULL;
    struct hg1_optics_backend_status status = {0};
    struct hg1_optics_replay_summary result = {0};
    struct hg1_optics_bus bus;
    int err;
    unsigned before;
    if (!out) return -EINVAL;
    memory_setup(&memory, fail_at, scenario);
    bus = (struct hg1_optics_bus){&memory, memory_read, memory_write,
                                memory_delay, memory_time, memory_inhibit};
    err = hg1_optics_backend_create(data, size, mode, &bus, &backend);
    if (!err) err = hg1_optics_backend_cold(backend, 2000000);
    if (!err) err = hg1_optics_backend_fsu(backend);
    if (!err) err = hg1_optics_backend_ddm(backend);
    if (backend) hg1_optics_backend_status(backend, &status);
    if (stopped) {
        before = memory.calls;
        if (status.error) {
            if (hg1_optics_backend_cold(backend, 2000000) != status.error ||
                hg1_optics_backend_fsu(backend) != status.error ||
                hg1_optics_backend_ddm(backend) != status.error || memory.calls != before)
                err = -EPROTO;
        }
        *stopped = memory.calls;
    }
    result.error = err;
    result.reads = memory.reads; result.writes = memory.writes;
    result.delays = memory.delays; result.inhibit_requests = memory.inhibits;
    result.simulated_elapsed_us = memory.elapsed;
    result.simulated = true;
    result.cold_started = status.cold_started;
    result.cold_configured = status.cold_configured;
    result.post_cold_configured = status.post_cold_configured;
    result.fsu_pending = status.fsu_pending;
    result.fsu_adjusted = status.fsu_adjusted;
    result.ddm_valid = status.ddm_valid;
    hg1_optics_backend_destroy(backend);
    *out = result;
    return err;
}

int hg1_optics_cold_replay(const uint8_t *data, size_t size, unsigned mode,
                          struct hg1_optics_replay_summary *out)
{ return replay(data, size, mode, 0, 0, out, NULL); }

#ifdef HG1_OPTICS_BACKEND_TEST
int hg1_optics_replay_inject(const uint8_t *data, size_t size, unsigned mode,
                            unsigned fail_at, unsigned scenario,
                            struct hg1_optics_replay_summary *out, unsigned *stopped)
{ return replay(data, size, mode, fail_at, scenario, out, stopped); }
#endif
