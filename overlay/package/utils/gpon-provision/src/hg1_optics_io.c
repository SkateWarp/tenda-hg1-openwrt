/* SPDX-License-Identifier: GPL-2.0-only */
#include "hg1_optics_backend_compat.h"

static int failure(struct hg1_optics_map *map, int error)
{
    if (error && !map->error) map->error = error < 0 ? error : -EIO;
    return map->error;
}

int hg1_map_read(struct hg1_optics_map *map, unsigned reg, unsigned *out)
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

int hg1_map_write(struct hg1_optics_map *map, unsigned reg, unsigned value)
{
    if (map->error) return map->error;
    if (reg > 1023 || value > 255) return failure(map, -EINVAL);
    return failure(map, map->bus.write(map->bus.context, reg, (uint8_t)value));
}

int hg1_map_write_bits(struct hg1_optics_map *map, unsigned reg, unsigned mask, unsigned value)
{
    unsigned old;
    int err;
    if (map->error) return map->error;
    if (!mask || mask > 255 || (value & ~mask)) return failure(map, -EINVAL);
    err = hg1_map_read(map, reg, &old);
    return err ? err : hg1_map_write(map, reg, (old & ~mask) | value);
}
