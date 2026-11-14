/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HG1_OPTICS_BACKEND_H
#define HG1_OPTICS_BACKEND_H
#include "hg1_optics.h"
#ifndef __KERNEL__
#include <stdbool.h>
#endif

/* Memory-replay backend contract. The kernel runtime has its own lifecycle.
 * For this backend the owner must supply
 * exclusive, bounded direct-byte operations and retain TX inhibition through
 * destruction. No callback releases TX. Call APIs serially, never reentrantly.
 * Physical inhibition must survive reset and cold writes that disable TXDIS
 * pin control. GPIO readback alone does not satisfy that contract.
 * Callbacks return zero or negative errno and must not log unit parameters. */
struct hg1_optics_bus {
    void *context;
    int (*read)(void *, unsigned, uint8_t *);
    int (*write)(void *, unsigned, uint8_t);
    int (*delay_us)(void *, unsigned, unsigned);
    uint64_t (*time_us)(void *);
    int (*inhibit)(void *);
};
struct hg1_optics_backend;
enum hg1_optics_channel {
    HG1_OPTICS_TEMPERATURE, HG1_OPTICS_VCC, HG1_OPTICS_BIAS_CURRENT,
    HG1_OPTICS_TX_POWER, HG1_OPTICS_RX_POWER, HG1_OPTICS_CHANNELS
};
/* Integer units avoid floating point on the RLX core. Each timestamp is the
 * monotonic completion time of that channel's last successful cycle. The
 * consumer must impose its own age limit. Validity does not mean activation. */
struct hg1_optics_sample {
    int temperature_q8, vcc_100uv, bias_2ua;
    uint32_t tx_power_01uw, rx_power_01uw;
    uint64_t sampled_us[HG1_OPTICS_CHANNELS];
    unsigned valid_channels;
};
struct hg1_optics_backend_status {
    int error;
    bool cold_started, cold_configured, post_cold_configured;
    bool fsu_pending, fsu_adjusted, ddm_valid;
};
int hg1_optics_backend_create(const uint8_t *, size_t, unsigned,
                              const struct hg1_optics_bus *, struct hg1_optics_backend **);
int hg1_optics_backend_cold(struct hg1_optics_backend *, unsigned timeout_us);
int hg1_optics_backend_fsu(struct hg1_optics_backend *);
/* Requires cold/post-cold setup, not completed FSU. The sequencer retains
 * per-cycle busy/ERC readiness checks; sampling does not change FSU state. */
int hg1_optics_backend_ddm(struct hg1_optics_backend *);
/* Cached read only: never triggers I/O or calibration. Zeroes output and
 * returns -ENODATA before a sample, or the sticky error after a failed cycle. */
int hg1_optics_backend_sample(const struct hg1_optics_backend *, struct hg1_optics_sample *);
int hg1_optics_backend_status(const struct hg1_optics_backend *, struct hg1_optics_backend_status *);
void hg1_optics_backend_destroy(struct hg1_optics_backend *);

struct hg1_optics_replay_summary {
    int error;
    unsigned reads, writes, delays, inhibit_requests;
    uint64_t simulated_elapsed_us;
    bool simulated, hardware_access, transmission_enabled;
    bool cold_started, cold_configured, post_cold_configured;
    bool fsu_pending, fsu_adjusted, ddm_valid;
};
/* Replay only on its private memory bus; no hardware callbacks are accepted.
 * Even when this returns success, all readings/statuses were simulated. */
int hg1_optics_cold_replay(const uint8_t *, size_t, unsigned,
                          struct hg1_optics_replay_summary *);
#endif
