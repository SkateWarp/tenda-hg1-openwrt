/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HG1_OPTICS_H
#define HG1_OPTICS_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stddef.h>
#include <stdint.h>
#endif

#define HG1_OPTICS_PARAMETER_BYTES 1566U
#define HG1_OPTICS_TEMPERATURE_SAMPLES 14U
#define HG1_OPTICS_TX_SAMPLES 10U
#define HG1_OPTICS_RX_SAMPLES 60U
#define HG1_OPTICS_BIAS 1U
#define HG1_OPTICS_MODULATION 2U

/*
 * Pure HG1 RTL8290B format/measurement helpers. No bus, file, clock, reset,
 * allocation, register application or laser activation is performed here.
 * The caller owns unit provenance, immutable input, sampling order, readiness,
 * TX inhibition, locking and complete hardware startup. Validating this plan
 * never establishes those properties. Output objects change only on success;
 * they must not overlap inputs. Negative errno values carry no unit values.
 * Contract: V26 RTL8290B routines reviewed in the separate RE project. Older
 * modules are compared by the offline evidence audit, not silently assumed
 * to have identical runtime behavior.
 */
struct hg1_optics_plan {
    uint32_t fsu_target;       /* Stock full-current target, NOT initial DAC. */
    uint32_t tx_reference;
    uint32_t tx_scale, tx_offset;
    uint32_t rx_quadratic, rx_linear, rx_offset, rx_zero;
    uint32_t rx_cal_a, rx_cal_b, rx_cal_offset, rx_compensation;
    uint16_t initial_bias, initial_modulation;
    uint16_t fsu_reference;
    uint16_t initial_register_count;
    uint8_t mode, apc_uses_lut, loop_mode, hardware_loop_bits;
    uint8_t apd_uses_lut, fsu_pending, fsu_adjustment_enabled;
    uint8_t fsu_stock_defaults_required, fsu_interval_ticks;
    uint8_t apc_gain, erc_gain, average_current_gain, tx_reference_gain;
    uint8_t tx_erc_patch, rx_minimum_unbounded;
    int8_t temperature_bias;
};

struct hg1_optics_codes {
    uint16_t bias, modulation;
    uint8_t write_mask;        /* No value for a channel omitted by LUT policy. */
};

struct hg1_optics_register {
    uint16_t address;          /* Direct logical bank address, never IROM. */
    uint8_t value;
};

struct hg1_optics_rx_adc {
    uint32_t a, b, c, offset, reference; /* Unshifted 24-bit ADC readings. */
};

int hg1_optics_parse(const uint8_t *data, size_t size, unsigned mode,
                     struct hg1_optics_plan *out);
/* The initial A4 count is metadata: data[0x201] programs register 0x200. */
int hg1_optics_initial_register(const uint8_t *data, size_t size, unsigned mode,
                                unsigned index, struct hg1_optics_register *out);
/* 14 raw nine-bit samples, clamp 233..383, discard two at each end. */
int hg1_optics_temperature_index(const uint16_t samples[14], unsigned *out);
int hg1_optics_apc(const uint8_t *data, size_t size, unsigned mode,
                   const uint16_t samples[14], struct hg1_optics_codes *out);
int hg1_optics_apd(const uint8_t *data, size_t size, unsigned mode,
                   const uint16_t samples[14], uint8_t *out);
/* Current register code to stock full-current units; DDM bias uses half. */
int hg1_optics_current(unsigned code, uint32_t *out);
/* status is the fresh FSU status at 0x31d after selecting 0xb0. Pending =>
 * -EAGAIN. Zero target/reference select the documented stock algorithm
 * constants 50000/333, flagged by fsu_stock_defaults_required. These constants
 * are not calibration borrowed from another unit and do not authorize TX. The owner
 * must bound retries and hold TX inhibited while applying both new DACs. */
int hg1_optics_fsu(const uint8_t *data, size_t size, unsigned mode,
                   unsigned status, unsigned bias_code, unsigned modulation_code,
                   const uint16_t samples[14], struct hg1_optics_codes *out);
/* Temperature Q8; fractional byte is captured AFTER the 14 whole samples. */
int hg1_optics_ddm_temperature(const uint8_t *data, size_t size, unsigned mode,
                               const uint16_t samples[14], uint8_t fraction,
                               int32_t *out);
/* VCC uses unshifted 24-bit ADC values and returns 100-uV units. */
int hg1_optics_ddm_vcc(uint32_t adc, uint32_t offset, uint32_t supply, uint32_t *out);
/* VMPD consumes unshifted 24-bit samples and shifts each right by two. */
int hg1_optics_vmpd(uint32_t adc, uint32_t offset, uint32_t signal, uint32_t *out);
int hg1_optics_tx_sample(uint32_t vmpd, uint32_t baseline, unsigned gain,
                         unsigned gain_mode, uint32_t *out);
/* Ten successfully acquired samples; calibrated TX result is in 0.1-uW units.
 * gain_mode is bits 7:6 of fresh register 0x246 (0..3), gain is 0x23a. */
int hg1_optics_ddm_tx(const uint8_t *data, size_t size, unsigned mode,
                      const uint32_t samples[10], unsigned gain, unsigned gain_mode,
                      uint32_t *out);
int hg1_optics_rx_sample(const uint8_t *data, size_t size, unsigned mode,
                         unsigned temperature_index, const struct hg1_optics_rx_adc *adc,
                         uint32_t *out);
/* 60 acquired RX samples, discard 5 low/high; result is stock 0.1-uW word. */
int hg1_optics_ddm_rx(const uint8_t *data, size_t size, unsigned mode,
                      const uint32_t samples[60], uint32_t *out);

#endif
