/* SPDX-License-Identifier: GPL-2.0-only */
/* Reuse the private memory fixture, never a device-backed bus. */
#include "hg1_optics_replay.c"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    uint8_t data[1566] = {0};
    struct memory_bus memory;
    struct hg1_optics_backend *backend = NULL;
    struct hg1_optics_backend_status status;
    struct hg1_optics_sample first, next, empty = {0};
    unsigned calls;
    memory_setup(&memory, 0, 0);
    struct hg1_optics_bus bus = {&memory, memory_read, memory_write,
                                 memory_delay, memory_time, memory_inhibit};
    data[512] = 133; data[264] = 0x9c; data[265] = 0x40;
    data[1440] = 1; data[1356] = 0x20;
    assert(hg1_optics_backend_create(data, sizeof(data), 0, &bus, &backend) == 0);
    memset(&next, 0xff, sizeof(next));
    assert(hg1_optics_backend_sample(backend, &next) == -ENODATA);
    assert(!memcmp(&next, &empty, sizeof(next)));
    assert(!memory.calls);
    assert(hg1_optics_backend_ddm(backend) == -EAGAIN && !memory.calls);
    assert(!hg1_optics_backend_cold(backend, 2000000));
    /* The original DDMI worker runs while FSU still reports pending. */
    memory.registers[0x31d] = 0x43;
    assert(hg1_optics_backend_fsu(backend) == -EAGAIN);
    assert(!hg1_optics_backend_status(backend, &status));
    assert(status.fsu_pending && !status.ddm_valid);
    assert(!hg1_optics_backend_ddm(backend));
    assert(!hg1_optics_backend_status(backend, &status));
    assert(status.fsu_pending && status.ddm_valid);
    calls = memory.calls;
    assert(!hg1_optics_backend_sample(backend, &first));
    assert(memory.calls == calls);
    assert(first.valid_channels == 29); /* VCC is sampled in the next phase. */
    assert(!first.sampled_us[HG1_OPTICS_VCC]);
    for (unsigned i = 0; i < HG1_OPTICS_CHANNELS; i++)
        if (i != HG1_OPTICS_VCC) assert(first.sampled_us[i] == memory.elapsed);
    memory.elapsed += 5000;
    assert(!hg1_optics_backend_ddm(backend));
    assert(!hg1_optics_backend_sample(backend, &next));
    assert(next.valid_channels == 31);
    assert(next.temperature_q8 == first.temperature_q8 && next.bias_2ua == first.bias_2ua);
    assert(next.sampled_us[HG1_OPTICS_TEMPERATURE] == first.sampled_us[HG1_OPTICS_TEMPERATURE]);
    assert(next.sampled_us[HG1_OPTICS_BIAS_CURRENT] == first.sampled_us[HG1_OPTICS_BIAS_CURRENT]);
    assert(next.sampled_us[HG1_OPTICS_VCC] == memory.elapsed);
    assert(next.sampled_us[HG1_OPTICS_RX_POWER] > first.sampled_us[HG1_OPTICS_RX_POWER]);
    assert(!hg1_optics_backend_status(backend, &status) && status.fsu_pending);
    memory.registers[0x253] |= 0x10; /* A busy cycle must invalidate cached validity. */
    assert(hg1_optics_backend_ddm(backend) == -EAGAIN);
    assert(hg1_optics_backend_sample(backend, &next) == -ENODATA);
    assert(!memcmp(&next, &empty, sizeof(next)));
    memory.registers[0x253] &= ~0x10;
    assert(!hg1_optics_backend_ddm(backend));
    assert(!hg1_optics_backend_sample(backend, &next));
    assert(next.valid_channels == 29); /* Old VCC must not reappear. */
    memory.fail_at = memory.calls + 5; /* Failure during acquisition, not before it. */
    assert(hg1_optics_backend_ddm(backend) == -EIO);
    calls = memory.calls;
    assert(hg1_optics_backend_sample(backend, &next) == -EIO);
    assert(!memcmp(&next, &empty, sizeof(next)));
    assert(!hg1_optics_backend_status(backend, &status));
    assert(status.error == -EIO && !status.ddm_valid);
    assert(hg1_optics_backend_ddm(backend) == -EIO);
    assert(memory.calls == calls);
    hg1_optics_backend_destroy(backend);
    /* A factory mode that needs ERC readiness must still defer that cycle. */
    memory_setup(&memory, 0, 0);
    data[1500] = 1;
    assert(!hg1_optics_backend_create(data, sizeof(data), 0, &bus, &backend));
    assert(!hg1_optics_backend_cold(backend, 2000000));
    memory.registers[0x31d] = 0x43;
    assert(hg1_optics_backend_ddm(backend) == -EAGAIN);
    assert(hg1_optics_backend_sample(backend, &next) == -ENODATA);
    assert(!hg1_optics_backend_status(backend, &status));
    assert(status.fsu_pending && !status.ddm_valid && !status.error);
    hg1_optics_backend_destroy(backend);
    /* A zero TX accumulator is observed without bursts. Keep the cycle and
     * pending FSU alive; zero is not a logarithmic optical-power reading. */
    memory_setup(&memory, 0, 0);
    data[1500] = 0;
    assert(!hg1_optics_backend_create(data, sizeof(data), 0, &bus, &backend));
    assert(!hg1_optics_backend_cold(backend, 2000000));
    memory.registers[0x31d] = 0x43;
    memory.registers[0x3b3] = memory.registers[0x3b4] = memory.registers[0x3b5] = 0;
    assert(!hg1_optics_backend_ddm(backend));
    assert(!hg1_optics_backend_sample(backend, &next));
    assert(next.valid_channels == 29 && !next.tx_power_01uw);
    assert(!hg1_optics_backend_status(backend, &status));
    assert(status.fsu_pending && status.ddm_valid && !status.error);
    assert(!hg1_optics_backend_ddm(backend));
    assert(!hg1_optics_backend_sample(backend, &next) && next.valid_channels == 31);
    hg1_optics_backend_destroy(backend);
    /* The separate cold VMPD input still requires a usable signal. */
    memory_setup(&memory, 0, 0);
    memory.registers[0x30b] = memory.registers[0x30c] = memory.registers[0x30d] = 0;
    assert(!hg1_optics_backend_create(data, sizeof(data), 0, &bus, &backend));
    assert(hg1_optics_backend_cold(backend, 2000000) == -ENODATA);
    calls = memory.calls;
    assert(hg1_optics_backend_ddm(backend) == -ENODATA && memory.calls == calls);
    hg1_optics_backend_destroy(backend);
    puts("{\"passed\":true,\"alternating_channels\":true,\"per_channel_timestamps\":true,"
         "\"cached_read_has_no_io\":true,\"failed_cycle_invalidates_sample\":true,"
         "\"samples_while_fsu_pending\":true,\"erc_readiness_retained\":true,"
         "\"empty_tx_keeps_sampling\":true,\"cold_zero_signal_still_fatal\":true}");
    return 0;
}
