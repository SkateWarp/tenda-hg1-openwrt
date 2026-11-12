/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Portable HG1 RTL8290B calibration mathematics. Derived from the reviewed
 * contracts in rtl9602c-linux/src/drivers/mfd/rtl8290b-startup.c and its pinned
 * V26 disassembly evidence; no vendor binary or per-unit constants included.
 * Stock arithmetic uses wrapping unsigned words. Signed conversion/division
 * and arithmetic shifts below explicitly reproduce MIPS rounding without C UB.
 * This file describes data/calculations only, never a hardware startup sequence.
 */
#include "hg1_optics.h"
#include <errno.h>
#include <limits.h>
#include <string.h>

static uint16_t be16(const uint8_t *p)
{ return (uint16_t)(((unsigned)p[0] << 8) | p[1]); }
static uint32_t be32(const uint8_t *p)
{ return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static int32_t signed32(uint32_t v)
{ return v & UINT32_C(0x80000000) ? -1 - (int32_t)~v : (int32_t)v; }
static int32_t signed16(uint32_t v)
{ return v & 0x8000U ? (int32_t)(v & 0xffffU) - 65536 : (int32_t)(v & 0xffffU); }
static int32_t floor_div(int32_t v, unsigned divisor)
{ return v < 0 ? -1 - (int32_t)((uint32_t)(-1 - v) / divisor) : v / (int32_t)divisor; }
static uint32_t abs32(uint32_t v)
{ return v & UINT32_C(0x80000000) ? 0U - v : v; }

struct limit { uint8_t offset; uint16_t exclusive; };
/* Offset relative to 1400; consumed TX/RX, APC, FSU and cold fields. */
static const struct limit limits[] = {
    {16,2},{17,2},{8,4},{91,2},{4,2},{5,2},{6,2},{7,64},{9,2},
    {10,4},{11,2},{12,2},{13,16},{14,4},{15,16},{49,2},{3,8},
    {50,4},{51,2},{90,2},{71,2},{72,2},{62,8},{64,2},{65,2},
    {61,128},{68,4},{63,4},{67,2},{69,2},{70,2},{73,2},{74,2},
    {66,4},{84,2},{0,2},{52,2},{60,4},{75,2},{76,2},{77,2},
    {78,2},{85,4},{102,5},{53,2},{54,8},{39,4},{93,4},{94,4},
    {55,2},{56,2},{57,2},{58,4},{59,4},{19,4},{31,8},{32,8},
    {41,2},{42,4},{43,4},{44,4},{45,2},{46,4},{47,4},{48,4},
    {95,2},{96,2},{97,2},{24,4},{25,2},{33,2},{40,2},
    {1,8},{2,8},{98,4},{99,2},{79,2},{80,16},{82,16},{100,2}
};

int hg1_optics_parse(const uint8_t *d, size_t n, unsigned mode,
                     struct hg1_optics_plan *out)
{
    static const uint8_t loop_bits[] = {0,3,1,2};
    struct hg1_optics_plan p = {0};
    const uint8_t *a;
    unsigned i, rate;
    if (!d || !out || n < HG1_OPTICS_PARAMETER_BYTES || mode > 2)
        return -EINVAL;
    /* All three shipped layouts have 133 A4 bytes. Unknown extents are not
     * silently allowed to write unreviewed direct engine/control registers. */
    if (d[512] != 133)
        return -EPROTO;
    a = d + 1400;
    for (i = 0; i < sizeof(limits) / sizeof(limits[0]); i++)
        if (a[limits[i].offset] >= limits[i].exclusive)
            return -ERANGE;
    if ((a[53] && a[18] > 7) || (a[101] != 1 && (a[20] > 15 || a[22] > 15)))
        return -ERANGE;
    if (mode == 2) {
        if (a[128] > 15 || a[129] > 31 || a[130] > 7 || a[131] > 3 || a[133] > 1)
            return -ERANGE;
    } else if (a[27] > 15 || a[28] > 31 || a[29] > 7 || a[34] > 1 || (!mode && a[30] > 3))
        return -ERANGE;
    p.mode = (uint8_t)mode;
    p.apc_uses_lut = a[101] == 1;
    if (!p.apc_uses_lut) {
        p.initial_bias = be16(a + 20);
        p.initial_modulation = be16(a + 22);
    }
    p.loop_mode = a[24]; p.hardware_loop_bits = loop_bits[a[24]];
    p.apd_uses_lut = !a[0];
    p.fsu_pending = a[40] && !a[107];
    p.fsu_target = be32(d + (mode ? 1554 : 1546));
    p.fsu_reference = be16(d + 1558);
    p.fsu_stock_defaults_required = !p.fsu_target || !p.fsu_reference;
    p.fsu_adjustment_enabled = (d[1560] == 0 || d[1560] == 2) && be32(d + 1354);
    rate = a[108] >= 1 && a[108] <= 100 ? 100 / a[108] : 100;
    p.fsu_interval_ticks = (uint8_t)(100 / rate);
    p.initial_register_count = 256 + 128 + 133;
    p.apc_gain = a[31]; p.erc_gain = a[32]; p.average_current_gain = a[26];
    p.tx_reference_gain = a[109]; p.tx_erc_patch = a[100];
    p.tx_reference = be32(d + 1524);
    p.tx_scale = be32(d + 1372); p.tx_offset = be32(d + 1376);
    p.rx_quadratic = be32(d + 1350); p.rx_linear = be32(d + 1354);
    p.rx_offset = be32(d + 1358); p.rx_zero = be32(d + 1362);
    p.rx_cal_a = be32(d + 1392); p.rx_cal_b = be32(d + 1388);
    p.rx_cal_offset = be32(d + 1396); p.rx_compensation = be32(d + 1520);
    p.temperature_bias = (int8_t)((int)(d[1384] & 127) - (int)(d[1384] & 128));
    p.rx_minimum_unbounded = !!d[1541];
    *out = p;
    return 0;
}

int hg1_optics_initial_register(const uint8_t *d, size_t n, unsigned mode,
                                unsigned index, struct hg1_optics_register *out)
{
    struct hg1_optics_plan p;
    struct hg1_optics_register r;
    int err = hg1_optics_parse(d, n, mode, &p);
    if (err) return err;
    if (!out) return -EINVAL;
    if (index >= p.initial_register_count) return -ERANGE;
    r.address = (uint16_t)(index < 384 ? index : index - 384 + 512);
    r.value = d[index < 384 ? index : index - 384 + 513];
    *out = r;
    return 0;
}

int hg1_optics_temperature_index(const uint16_t input[14], unsigned *out)
{
    uint16_t sorted[14];
    unsigned i, j, sum = 0, value;
    if (!input || !out) return -EINVAL;
    for (i = 0; i < 14; i++) {
        if (input[i] > 511) return -ERANGE;
        value = input[i] < 233 ? 233 : input[i] > 383 ? 383 : input[i];
        for (j = i; j && sorted[j - 1] > value; j--) sorted[j] = sorted[j - 1];
        sorted[j] = (uint16_t)value;
    }
    for (i = 2; i < 12; i++) sum += sorted[i];
    *out = sum / 10 - 233;
    return 0;
}

int hg1_optics_apc(const uint8_t *d, size_t n, unsigned mode,
                   const uint16_t samples[14], struct hg1_optics_codes *out)
{
    struct hg1_optics_plan p;
    struct hg1_optics_codes c = {0};
    unsigned index;
    int err = hg1_optics_parse(d, n, mode, &p);
    if (err) return err;
    if (!out) return -EINVAL;
    if (!p.apc_uses_lut) {
        c.bias = p.initial_bias; c.modulation = p.initial_modulation;
        c.write_mask = HG1_OPTICS_BIAS | HG1_OPTICS_MODULATION;
    } else {
        if ((err = hg1_optics_temperature_index(samples, &index))) return err;
        if (!p.loop_mode || p.loop_mode == 3) {
            c.bias = (uint16_t)d[1024 + 2 * index] << 4; c.write_mask |= HG1_OPTICS_BIAS;
        }
        if (!p.loop_mode || p.loop_mode == 2) {
            c.modulation = (uint16_t)d[1025 + 2 * index] << 4; c.write_mask |= HG1_OPTICS_MODULATION;
        }
    }
    *out = c;
    return 0;
}

int hg1_optics_apd(const uint8_t *d, size_t n, unsigned mode,
                   const uint16_t samples[14], uint8_t *out)
{
    struct hg1_optics_plan p;
    unsigned index;
    int err = hg1_optics_parse(d, n, mode, &p);
    if (err) return err;
    if (!out) return -EINVAL;
    if (!p.apd_uses_lut) return -ENODATA;
    if ((err = hg1_optics_temperature_index(samples, &index))) return err;
    *out = d[768 + index];
    return 0;
}

int hg1_optics_current(unsigned code, uint32_t *out)
{
    if (!out) return -EINVAL;
    if (code > 4095) return -ERANGE;
    *out = ((uint32_t)code * 100000U >> 13) << 1;
    return 0;
}

int hg1_optics_fsu(const uint8_t *d, size_t n, unsigned mode,
                   unsigned status, unsigned bias_code, unsigned modulation_code,
                   const uint16_t samples[14], struct hg1_optics_codes *out)
{
    struct hg1_optics_plan p;
    struct hg1_optics_codes c = {0};
    uint32_t bias, modulation, target, step;
    unsigned index, reference;
    int32_t next;
    int err = hg1_optics_parse(d, n, mode, &p);
    if (err) return err;
    if (!out) return -EINVAL;
    if (status > 255) return -ERANGE;
    if (!p.fsu_pending) { *out = c; return 0; }
    if ((status & 0x30) != 0x30) return -EAGAIN;
    if (!p.fsu_adjustment_enabled) { *out = c; return 0; }
    if ((err = hg1_optics_current(bias_code, &bias)) ||
        (err = hg1_optics_current(modulation_code, &modulation)) ||
        (err = hg1_optics_temperature_index(samples, &index))) return err;
    target = p.fsu_target ? p.fsu_target : 50000U;
    reference = p.fsu_reference ? p.fsu_reference : 333U;
    /* Reject overflow instead of emitting a wrapped optical current request. */
    if (target > UINT32_MAX / 18U) return -ERANGE;
    step = target * 18U / 300U;
    index += 233;
    if (index >= reference) {
        uint64_t adjusted = (uint64_t)target + (index - reference) * (uint64_t)step;
        if (adjusted > UINT32_MAX) return -ERANGE;
        target = adjusted > 80000 ? 80000 : (uint32_t)adjusted;
    }
    if (target > UINT32_MAX / 8U) return -ERANGE;
    if (modulation >= (target << 3) / 10) { *out = c; return 0; }
    if (target > INT32_MAX) return -ERANGE;
    next = (int32_t)bias - (int32_t)((target - modulation) >> 1);
    if (next < 4000) next = 4000;
    modulation = target >> 1; bias = (uint32_t)next >> 1;
    if (modulation > 50000 || bias >= 50000) return -ERANGE;
    c.modulation = (uint16_t)(modulation == 50000 ? 4095 : (modulation << 13) / 100000);
    c.bias = (uint16_t)((bias << 13) / 100000);
    c.write_mask = HG1_OPTICS_BIAS | HG1_OPTICS_MODULATION;
    *out = c;
    return 0;
}

int hg1_optics_ddm_temperature(const uint8_t *d, size_t n, unsigned mode,
                               const uint16_t samples[14], uint8_t fraction,
                               int32_t *out)
{
    struct hg1_optics_plan p;
    unsigned index;
    uint16_t whole;
    uint32_t encoded;
    int err = hg1_optics_parse(d, n, mode, &p);
    if (err) return err;
    if (!out) return -EINVAL;
    if ((err = hg1_optics_temperature_index(samples, &index))) return err;
    whole = (uint16_t)((int)index + 233 - p.temperature_bias);
    encoded = (((uint32_t)whole - 273U) << 8) | fraction;
    *out = signed16(encoded);
    return 0;
}

int hg1_optics_ddm_vcc(uint32_t adc, uint32_t offset, uint32_t supply, uint32_t *out)
{
    uint32_t denominator, voltage;
    if (!out) return -EINVAL;
    if ((adc | offset | supply) > 0xffffffU) return -ERANGE;
    denominator = adc - offset;
    if (!denominator) return -ERANGE;
    voltage = (uint32_t)((uint64_t)(uint32_t)(supply - adc) * 1200000U / denominator);
    voltage += 1200000U;
    *out = voltage / 100;
    return 0;
}

int hg1_optics_vmpd(uint32_t adc, uint32_t offset, uint32_t signal, uint32_t *out)
{
    uint32_t denominator;
    if (!out) return -EINVAL;
    if ((adc | offset | signal) > 0xffffffU) return -ERANGE;
    adc >>= 2; offset >>= 2; signal >>= 2;
    if (!signal) return -ENODATA;
    denominator = adc - offset;
    if (!denominator) return -ERANGE;
    *out = (uint32_t)((uint64_t)(uint32_t)(signal - offset) * 1200U / denominator);
    return 0;
}

int hg1_optics_tx_sample(uint32_t vmpd, uint32_t baseline, unsigned gain,
                         unsigned gain_mode, uint32_t *out)
{
    int32_t power, shift;
    if (!out) return -EINVAL;
    if (gain > 255 || gain_mode > 3) return -ERANGE;
    if (!baseline) return -ENODATA;
    if (baseline == 0x8290b1 || baseline == 0x8290b2) return -ERANGE;
    power = floor_div(signed32((vmpd - baseline) * 1000U) / 1374, 16) + 50;
    if (power < 0) { *out = 0; return 0; }
    shift = gain < 64 ? 0 : (int32_t)((gain - 32) / 32);
    if (shift > 4) shift = 4;
    if (gain_mode == 1 || gain_mode == 2) shift -= (int32_t)gain_mode;
    *out = shift < 0 ? (uint32_t)power >> -shift : (uint32_t)power << shift;
    return 0;
}

#include "hg1_optics_gain.h"

int hg1_optics_ddm_tx(const uint8_t *d, size_t n, unsigned mode,
                      const uint32_t samples[10], unsigned gain, unsigned gain_mode,
                      uint32_t *out)
{
    struct hg1_optics_plan p;
    uint64_t sum = 0;
    uint32_t power, scaled, reference, difference, tenth;
    unsigned i;
    int err = hg1_optics_parse(d, n, mode, &p);
    if (err) return err;
    if (!samples || !out) return -EINVAL;
    if (gain > 255 || gain_mode > 3) return -ERANGE;
    for (i = 0; i < 10; i++) sum += samples[i];
    power = (uint32_t)(sum / 10);
    scaled = power * 1000U; reference = p.tx_reference;
    if (reference && p.tx_reference_gain && scaled) {
        reference *= hg1_gain_factor[gain];
        reference /= hg1_gain_factor[p.tx_reference_gain];
        if (gain_mode == 1 || gain_mode == 2) reference >>= gain_mode;
        if (scaled < reference) {
            difference = reference - scaled; tenth = reference / 10;
            if (difference > tenth && difference < tenth * 9U)
                power = (((difference << 2) / 5U) + scaled) / 1000U;
        }
    }
    power *= 10; power *= p.tx_scale;
    power = (power >> 8) + (uint32_t)floor_div(signed32(p.tx_offset * 10U), 32);
    *out = power;
    return 0;
}

static uint32_t resistance(const uint8_t *d)
{
    uint32_t value = be16(d);
    return value < 100 ? 1000 : (uint16_t)(value * 10U);
}

int hg1_optics_rx_sample(const uint8_t *d, size_t n, unsigned mode,
                         unsigned index, const struct hg1_optics_rx_adc *adc,
                         uint32_t *out)
{
    struct hg1_optics_plan p;
    uint32_t denominator, voltage, va, vc, delta, first, second;
    uint64_t numerator;
    int32_t threshold, hysteresis;
    int compensated, err = hg1_optics_parse(d, n, mode, &p);
    if (err) return err;
    if (!adc || !out) return -EINVAL;
    if (index > 150 || (adc->a | adc->b | adc->c | adc->offset | adc->reference) > 0xffffffU)
        return -ERANGE;
    threshold = signed16(be16(d + 1510)); hysteresis = signed16(be16(d + 1512));
    compensated = p.rx_zero && p.rx_cal_b && p.rx_cal_a && p.rx_cal_offset &&
                  p.rx_compensation && (int32_t)(index + 233) > threshold - hysteresis;
    if (compensated) {
        denominator = p.rx_cal_a - p.rx_cal_b;
        if (!denominator) return -ERANGE;
        numerator = ((uint64_t)adc->b - p.rx_cal_b) * 3300000U;
        numerator += ((uint64_t)adc->a - p.rx_cal_offset) * 3300U *
                     (uint64_t)(int64_t)signed32(p.rx_compensation);
        voltage = (uint32_t)(numerator / denominator);
    } else {
        denominator = adc->reference - adc->offset;
        if (!denominator) return -ERANGE;
        va = (uint32_t)((uint64_t)(uint32_t)(adc->a - adc->offset) * 3300000U / denominator);
        vc = (uint32_t)((uint64_t)(uint32_t)(adc->c - adc->offset) * 3300000U / denominator);
        denominator = abs32(adc->c - adc->a);
        if (!denominator) return -ERANGE;
        delta = abs32(vc - va);
        numerator = (uint64_t)(int64_t)signed32(delta) *
                    (adc->b >= adc->a ? adc->b - adc->a : adc->a - adc->b);
        delta = (uint32_t)(numerator / denominator);
        voltage = adc->b >= adc->a ? va + delta : va - delta;
    }
    if (voltage < p.rx_zero) { *out = 0; return 0; }
    first = resistance(d + 1503); second = resistance(d + 1505);
    denominator = first * second;
    if (!denominator) return -ERANGE;
    delta = abs32(voltage - p.rx_zero);
    *out = (uint32_t)((uint64_t)(int64_t)signed32(delta) * ((first + second) * 1000U) / denominator);
    return 0;
}

int hg1_optics_ddm_rx(const uint8_t *d, size_t n, unsigned mode,
                      const uint32_t samples[60], uint32_t *out)
{
    struct hg1_optics_plan p;
    uint32_t sorted[60], average, divisor, x, square, combined;
    uint64_t sum = 0, quadratic;
    int32_t result;
    unsigned i, j;
    int err = hg1_optics_parse(d, n, mode, &p);
    if (err) return err;
    if (!samples || !out) return -EINVAL;
    for (i = 0; i < 60; i++) {
        for (j = i; j && sorted[j - 1] > samples[i]; j--) sorted[j] = sorted[j - 1];
        sorted[j] = samples[i];
    }
    for (i = 5; i < 55; i++) sum += sorted[i];
    average = (uint32_t)(sum / 50);
    divisor = average < 65536 ? 10 : 100;
    x = average / divisor; square = (x * x) / 1000U;
    quadratic = (uint64_t)(int64_t)signed32(p.rx_quadratic);
    quadratic *= divisor * divisor; quadratic *= square;
    combined = (uint32_t)(quadratic / 0x40000000U);
    combined += divisor * ((x * p.rx_linear) >> 13);
    combined += (uint32_t)(signed32(p.rx_offset * 1000U) / 4096);
    result = signed32(combined) / 100;
    if (!p.rx_minimum_unbounded && result < 11) result = 11;
    *out = (uint32_t)result;
    return 0;
}
