/* SPDX-License-Identifier: GPL-2.0-only */
#include "hg1_optics_backend.h"
#include "hg1_optics_sequence.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

_Static_assert((int)HG1_OPTICS_TEMPERATURE == (int)RTL8290B_DDMI_TEMPERATURE &&
               (int)HG1_OPTICS_VCC == (int)RTL8290B_DDMI_VCC &&
               (int)HG1_OPTICS_BIAS_CURRENT == (int)RTL8290B_DDMI_BIAS &&
               (int)HG1_OPTICS_TX_POWER == (int)RTL8290B_DDMI_TX_POWER &&
               (int)HG1_OPTICS_RX_POWER == (int)RTL8290B_DDMI_RX_POWER,
               "DDMI channel masks must match the sequencer");

struct hg1_optics_backend {
    struct regmap map;
    struct hg1_seq_startup start;
    uint8_t parameters[HG1_OPTICS_PARAMETER_BYTES];
    struct hg1_optics_sample sample;
};

static int failure(struct regmap *map, int error)
{
    if (error && !map->error) map->error = error < 0 ? error : -EIO;
    return map->error;
}

int hg1_regmap_read(struct regmap *map, unsigned reg, unsigned *out)
{
    uint8_t value;
    int err;
    if (map->error) return map->error;
    if (!out || reg > 1023) return failure(map, -EINVAL);
    err = map->bus.read(map->bus.context, reg, &value);
    if (err) return failure(map, err);
    *out = value;
    return 0;
}

int hg1_regmap_write(struct regmap *map, unsigned reg, unsigned value)
{
    if (map->error) return map->error;
    if (reg > 1023 || value > 255) return failure(map, -EINVAL);
    return failure(map, map->bus.write(map->bus.context, reg, (uint8_t)value));
}

int hg1_regmap_write_bits(struct regmap *map, unsigned reg, unsigned mask, unsigned value)
{
    unsigned old;
    int err;
    if (map->error) return map->error;
    if (!mask || mask > 255 || (value & ~mask)) return failure(map, -EINVAL);
    err = hg1_regmap_read(map, reg, &old);
    return err ? err : hg1_regmap_write(map, reg, (old & ~mask) | value);
}

static int enter(struct hg1_optics_backend *b)
{
    int err;
    if (!b) return -EINVAL;
    if (b->start.error) return b->start.error;
    if (b->map.error) return b->start.error = b->map.error;
    err = b->map.bus.inhibit(b->map.bus.context);
    if (err) return b->start.error = failure(&b->map, err);
    return 0;
}

int hg1_optics_backend_create(const uint8_t *data, size_t size, unsigned mode,
                              const struct hg1_optics_bus *bus, struct hg1_optics_backend **out)
{
    struct hg1_optics_plan plan;
    struct hg1_optics_backend *b;
    int err;
    if (!bus || !out || !bus->read || !bus->write || !bus->delay_us || !bus->time_us || !bus->inhibit)
        return -EINVAL;
    err = hg1_optics_parse(data, size, mode, &plan);
    if (err) return err;
    if (plan.fsu_target > UINT32_MAX / 18U) return -ERANGE;
    b = calloc(1, sizeof(*b));
    if (!b) return -ENOMEM;
    b->map.bus = *bus;
    b->start.map = &b->map;
    b->start.mode = mode;
    memcpy(b->parameters, data, sizeof(b->parameters));
    *out = b;
    return 0;
}

int hg1_optics_backend_cold(struct hg1_optics_backend *b, unsigned timeout_us)
{
    struct hg1_seq_startup_timeouts timeouts;
    int err;
    if (!b || !timeout_us || timeout_us > 5000000) return -EINVAL;
    if (b->start.cold_started && !b->start.error) return -EALREADY;
    if ((err = enter(b))) return err;
    timeouts.power_on = timeouts.rcal = timeouts.ready = timeout_us;
    err = hg1_seq_cold_init(&b->start, b->parameters, sizeof(b->parameters), &timeouts);
    if (!err) err = hg1_seq_post_cold_init(&b->start, b->parameters, sizeof(b->parameters));
    return err;
}

int hg1_optics_backend_fsu(struct hg1_optics_backend *b)
{
    int err;
    if (!b) return -EINVAL;
    if (b->start.error) return b->start.error;
    if (!b->start.post_cold_configured) return -EAGAIN;
    if ((err = enter(b))) return err;
    return hg1_seq_fsu_check(&b->start, b->parameters, sizeof(b->parameters));
}

int hg1_optics_backend_ddm(struct hg1_optics_backend *b)
{
    struct hg1_seq_ddmi_result result;
    struct hg1_optics_sample next;
    uint64_t now;
    int err;
    if (!b) return -EINVAL;
    err = b->start.error ? b->start.error : b->map.error;
    if (err) goto invalid;
    if (!b->start.post_cold_configured || b->start.fsu_pending) {
        err = -EAGAIN;
        goto invalid;
    }
    if ((err = enter(b))) goto invalid;
    err = hg1_seq_ddmi_cycle(&b->start, b->parameters, sizeof(b->parameters), &result);
    if (err) goto invalid;
    next = b->sample;
    now = b->map.bus.time_us(b->map.bus.context);
    /* The low-level sequencer alternates temperature/bias and VCC. Never
     * publish zero for a channel that was not measured in this cycle. */
    if (result.channels & (1u << RTL8290B_DDMI_TEMPERATURE))
        next.temperature_q8 = result.temperature;
    if (result.channels & (1u << RTL8290B_DDMI_VCC)) next.vcc_100uv = result.vcc;
    if (result.channels & (1u << RTL8290B_DDMI_BIAS)) next.bias_2ua = result.bias;
    if (result.channels & (1u << RTL8290B_DDMI_TX_POWER)) next.tx_power_01uw = result.tx_power;
    if (result.channels & (1u << RTL8290B_DDMI_RX_POWER)) next.rx_power_01uw = result.rx_power;
    for (unsigned i = 0; i < HG1_OPTICS_CHANNELS; i++)
        if (result.channels & (1u << i)) next.sampled_us[i] = now;
    next.valid_channels |= result.channels;
    b->sample = next;
    return 0;
invalid:
    memset(&b->sample, 0, sizeof(b->sample));
    return err;
}

int hg1_optics_backend_sample(const struct hg1_optics_backend *b, struct hg1_optics_sample *out)
{
    int err;
    if (!b || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    err = b->start.error ? b->start.error : b->map.error;
    if (err) return err;
    if (!b->sample.valid_channels) return -ENODATA;
    *out = b->sample;
    return 0;
}

int hg1_optics_backend_status(const struct hg1_optics_backend *b, struct hg1_optics_backend_status *out)
{
    struct hg1_optics_backend_status result;
    if (!b || !out) return -EINVAL;
    memset(&result, 0, sizeof(result));
    result.error = b->start.error ? b->start.error : b->map.error;
    result.cold_started = b->start.cold_started;
    result.cold_configured = b->start.cold_configured;
    result.post_cold_configured = b->start.post_cold_configured;
    result.fsu_pending = b->start.fsu_pending;
    result.fsu_adjusted = b->start.fsu_adjusted;
    result.ddm_valid = !result.error && b->sample.valid_channels != 0;
    *out = result;
    return 0;
}

void hg1_optics_backend_destroy(struct hg1_optics_backend *b)
{
    volatile uint8_t *p;
    size_t i;
    if (!b) return;
    /* No bus cleanup, reset, replay or release of TX inhibition. */
    p = (volatile uint8_t *)b;
    for (i = 0; i < sizeof(*b); i++) p[i] = 0;
    free(b);
}
