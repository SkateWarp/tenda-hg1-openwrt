/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HG1_OPTICS_SEQUENCE_H
#define HG1_OPTICS_SEQUENCE_H

#include "hg1_optics_backend_compat.h"

struct hg1_optics_map;

/* Positive elapsed-time budgets in microseconds, supplied by the owner. */
struct hg1_seq_startup_timeouts {
	u32 power_on;
	u32 rcal;
	u32 ready;
};

struct hg1_seq_startup_fault {
	u8 initial;
	u8 status;
	u8 extra;
	u8 init_status;
	u16 code;
	bool code_valid;
	bool action_applied;
};

/*
 * Private cold-start phases, not a device activation API. The future owner
 * must hold one sleepable lock across the entire startup, own the power/pins
 * and inhibit transmission. Keep the input immutable throughout that scope.
 * Initialize once with .map and .mode. An I/O error or invalid calibration result
 * permanently poisons this attempt.
 * Neither rearming nor recovery by replay is provided here.
 */
/* Only runtime DDMI supplies a guard. Other hardware users keep strict deadlines. */
enum hg1_ddmi_unit {
	HG1_DDMI_STRICT,
	HG1_DDMI_PASSIVE,
	HG1_DDMI_ADC,
};

struct hg1_ddmi_guard {
	bool (*late)(void);
	enum hg1_ddmi_unit unit;
};

struct hg1_seq_startup {
	struct hg1_optics_map *map;
	/* Optional board check after reset settling, before the parameter table. */
	int (*check_power_after_reset)(void *context);
	int error;
	unsigned int mode; /* Stock optical mode 0, 1 or 2; fixed for this attempt. */
	bool apc_configured;
	bool fsu_pending; /* Valid only after successful APC setup, with no error. */
	bool fsu_adjusted; /* A completed FSU check applied the current workaround. */
	bool vmpd_calibrated;
	bool apd_configured;
	u32 vmpd_value; /* Valid only after successful calibration, with no error. */
	bool cold_started;
	bool cold_configured; /* Does not imply FSU completion or optical readiness. */
	bool fault_sampled;
	bool txsd_fsu_seen; /* Runtime ERC-bin completion; distinct from fsu_pending. */
	bool ddmi_thresholds_configured; /* Only the two post-cold hardware limits. */
	bool post_cold_configured; /* Parameter I/O and limits; no workers started. */
	u8 fsu_interval_stock_ticks; /* Valid after post-cold setup; not milliseconds. */
	u8 ddmi_phase; /* Initially zero; alternates only after a complete cycle. */
	struct hg1_seq_startup_fault fault; /* Valid only when fault_sampled is set. */
#if defined(__KERNEL__) || defined(HG1_TEST_DDMI_GUARD)
	struct hg1_ddmi_guard *ddmi_guard;
#endif
};

/* Only the implemented startup phases are validated by this helper. */
int hg1_seq_startup_validate(const u8 *data, size_t size, unsigned int mode);
/* Requires parameter loading and hardware readiness; may leave FSU pending. */
int hg1_seq_apc_init(struct hg1_seq_startup *start, const u8 *data, size_t size);
/*
 * One FSU check after cold setup and the owner's calibration gate permit it.
 * Returns -EAGAIN while pending, 0 on completion/disabled, or a latched error.
 * The owner must schedule checks with a deadline; there is no FSU wait loop here.
 */
int hg1_seq_fsu_check(struct hg1_seq_startup *start, const u8 *data, size_t size);

struct hg1_seq_bandwidth_source {
	void *context;
	int (*read)(void *, unsigned, unsigned *);
	int (*write)(void *, unsigned, unsigned); /* SDK offsets, 32-bit words. */
	u32 ploam_state;
	u8 pon_mode; /* Stock PON_MODE, distinct from startup's optical mode. */
	bool calibrating;
};

struct hg1_seq_bandwidth_result {
	u32 max_group_length;
	u8 valid_entries;
	u8 groups;
	bool captured;
	bool adjustment_requested;
	bool adjusted;
};

/*
 * One private TX supervision cycle after cold/post-cold preparation. The future
 * owner must establish RTL9602C capture ownership, mode/clocks and the uncached
 * four-byte-stride map, then hold its sleepable optical/PON locks through capture
 * and adjustment. Keep the file and source state immutable under those locks.
 * No independent map, lock, worker or activation is installed here. The stock
 * worker waits 500 stock ticks before each cycle; this helper waits only the
 * capture's one tick (the port uses HZ=100). Hardware completion is unqualified.
 *
 * Disabled file/policy or non-GPON/O5 state returns a zero result without I/O.
 * Active calibration returns nonsticky -EBUSY. Overflow, malformed valid ranges
 * and empty captures return nonsticky -EOVERFLOW, -ERANGE and -ENODATA. None
 * permits adjustment or publishes output. Invalid entries are ignored; adjacent
 * surviving entries coalesce only for equal grouping IDs and contiguous ranges.
 * The four-bit grouping ID is not a qualified T-CONT identifier.
 *
 * Every actual group must be shorter than 125 before requesting the shared
 * current adjustment. Publish *result only on whole-cycle success, preserving
 * all FSU/cold/DDMI state. Every capture or optical I/O error latches the first
 * error and stops: no cleanup, subsequent service or replay recovery is allowed.
 * Device capture/DAC registers may remain partially changed after failure.
 */
int hg1_seq_bandwidth_service(struct hg1_seq_startup *start,
			      const u8 *data, size_t size,
			      const struct hg1_seq_bandwidth_source *source,
			      struct hg1_seq_bandwidth_result *result);

int hg1_seq_parameters_load(struct hg1_seq_startup *start,
			    const u8 *data, size_t size);
/* Requires reset, parameter loading and APC/VMPD initialization beforehand. */
int hg1_seq_tx_rx_init(struct hg1_seq_startup *start, const u8 *data, size_t size);
/* Requires APC setup; includes the cold path's saved DAC register bracket.
 * Empty signal samples contribute zero to the fixed 20-sample mean, as in
 * stock. An empty aggregate latches -ENODATA without publishing calibration. */
int hg1_seq_vmpd_calibrate(struct hg1_seq_startup *start, const u8 *data, size_t size);
/* Requires TX/RX setup; applies the initial temperature LUT only for p[0] == 0. */
int hg1_seq_apd_init(struct hg1_seq_startup *start, const u8 *data, size_t size);
/*
 * Full file-based cold sequence on a fresh attempt, under the owner's lock.
 * Keep transmission inhibited through FSU and runtime-supervision handoff.
 * Fault snapshots publish only after all applicable configuration I/O succeeds;
 * an observed hardware fault then latches -EIO and prevents cold_configured.
 */
int hg1_seq_cold_init(struct hg1_seq_startup *start, const u8 *data, size_t size,
		       const struct hg1_seq_startup_timeouts *timeouts);

/*
 * Program the hardware temperature/VCC limits once after cold setup and the
 * owner's user-parameter setup, before starting supervision. Reads the loaded
 * A2 limits and samples the internal ADC, with one scheduler-tick wait.
 * Requires the same owner lock, calibration exclusion and inhibited transmission.
 * A VCC result outside 24 bits writes the stock fallback 0xf0, then latches
 * -ERANGE; no ready state is published. I/O errors take precedence and stop all
 * further access. This is not live reconfiguration or a runtime activation API.
 */
int hg1_seq_ddmi_thresholds_init(struct hg1_seq_startup *start,
				 const u8 *data, size_t size);

/*
 * Complete the post-cold register preparation before starting any worker.
 * Applies optional user settings, disables RX logging, repeats the stock A0
 * programming pass, then sets the temperature/VCC limits. Publish the FSU
 * cadence and reset ERC-bin observation only after complete success.
 * Calibration coefficients and policies remain in the owner's immutable file;
 * existing private acquisition helpers consume them directly, without a vendor
 * runtime-parameter memory layout. This is not live file reload or activation.
 * Requires successful cold setup, no earlier threshold/post-cold setup, the
 * same owner lock/calibration exclusion, and inhibited transmission throughout.
 */
int hg1_seq_post_cold_init(struct hg1_seq_startup *start,
			  const u8 *data, size_t size);

struct hg1_seq_irq_result {
	u8 status[2];
	u8 mask[2];
	u8 detail;
	bool masks_valid;
	bool detail_valid;
	bool temperature_serviced; /* Mode 1 samples but does not change laser DACs. */
	bool apd_updated;
};

/*
 * One sleepable B-chip interrupt service after cold/post-cold setup. The owner
 * holds the same lock, keeps the file immutable and supplies its serialized
 * calibration state. Never call from hard IRQ context. Captures status and
 * temporarily masks interrupts while applying any permitted temperature LUTs.
 * Publishes *result only after all I/O, including mask restoration, succeeds.
 * A sticky I/O error stops immediately: masks/DACs may be partially changed;
 * no cleanup writes or replay recovery are attempted. Repeated successful
 * events are supported. This neither registers nor enables a physical IRQ,
 * and makes no assumption about status acknowledgment or GPIO polarity.
 */
int hg1_seq_irq_service(struct hg1_seq_startup *start, const u8 *data, size_t size,
			bool calibrating, struct hg1_seq_irq_result *result);

enum hg1_seq_ddmi_channel {
	RTL8290B_DDMI_TEMPERATURE,
	RTL8290B_DDMI_VCC,
	RTL8290B_DDMI_BIAS,
	RTL8290B_DDMI_TX_POWER, /* Uses hg1_seq_tx_power_refresh() and a u32 result. */
	RTL8290B_DDMI_RX_POWER, /* Uses hg1_seq_rx_power_refresh() and a u32 result. */
};

/*
 * Refresh one internal DDMI channel after cold setup. The owner must exclude
 * calibration and hold the same sleepable lock through sampling and publication.
 * Returns -EAGAIN, without latching an error, when the hardware DDMI gate is set.
 * Publishes the stock low-16-bit measurement and sticky alarm/warning bits.
 * Only after all I/O succeeds, returns the full stock value in *value: signed Q8
 * temperature, VCC in 100-uV units, or bias in 2-uA units. This is not a worker,
 * or an optical-ready indication. TX/RX use the unsigned interfaces below.
 * On failure, device registers may be partially updated; there is no rollback.
 */
int hg1_seq_ddmi_refresh(struct hg1_seq_startup *start, const u8 *data, size_t size,
			 enum hg1_seq_ddmi_channel channel, int *value);

/*
 * Ten-sample TX power with reference-current compensation and file calibration.
 * Same owner lock/calibration exclusion and error contract as DDMI above.
 * Requires successful cold/VMPD calibration; p[100] must be 0 or 1.
 * Hardware DDMI gating or pending ERC-bin completion returns nonsticky -EAGAIN.
 * The owner must bound retries. Zero calibration/invalid ADC samples and zero
 * denominators latch errors. Vendor PRBS command sentinels are not calibration.
 * Returns the full unsigned stock result in 0.1-uW units only after publication.
 */
int hg1_seq_tx_power_refresh(struct hg1_seq_startup *start,
			      const u8 *data, size_t size, u32 *value);

/* Same nonblocking acquisition, with optional deferral-cause metadata.
 * Clear *gate_busy before validation; set it only when the initial read-only
 * ADC gate returns -EAGAIN. No acquisition or ERC command has run in that case.
 * ERC deferral, invalid state and latched I/O errors leave it false. The owner
 * may wait only for that read-only gate within its existing guarded deadline;
 * this helper supplies no retry policy or optical readiness guarantee. */
int hg1_seq_tx_power_try(struct hg1_seq_startup *start,
			 const u8 *data, size_t size, u32 *value, bool *gate_busy);

/*
 * Sixty-sample RX power, discarding five samples from each end before applying
 * the file calibration. Preserves temperature-selected compensation and the
 * file's minimum-bound policy (byte 1541). Same owner/error contract as TX;
 * no VMPD dependency. The owner must allow 120 to 180 one-tick ADC waits.
 * Zero divisors latch -ERANGE; a DDMI hardware gate returns nonsticky -EAGAIN.
 * Returns full stock word bits in 0.1-uW units after successful publication.
 */
int hg1_seq_rx_power_refresh(struct hg1_seq_startup *start,
			      const u8 *data, size_t size, u32 *value);

struct hg1_seq_ddmi_result {
	u32 tx_power;
	u32 rx_power;
	int temperature;
	int vcc;
	int bias;
	u8 channels; /* BIT(enum hg1_seq_ddmi_channel); other fields are zero. */
};

#define HG1_SEQ_RX_SAMPLES 60

struct hg1_seq_rx_window {
	u32 samples[HG1_SEQ_RX_SAMPLES];
	unsigned int count;
};

struct hg1_seq_ddmi_work {
	struct hg1_seq_rx_window rx;
	u32 tx_power;
	bool active;
};

/* A positive RX sample budget bounds work between owner polls. EINPROGRESS
 * keeps complete samples and leaves the ADC ready for other operations.
 * Initialise *work to zero, and discard it when stopping or replacing the
 * optical session. The result and phase change only after a complete cycle.
 */
int hg1_seq_ddmi_step(struct hg1_seq_startup *start, const u8 *data, size_t size,
		      struct hg1_seq_ddmi_work *work, unsigned int rx_budget,
		      struct hg1_seq_ddmi_result *result);

/*
 * One whole internal DDMI cycle after post-cold preparation. The same owner
 * lock and calibration exclusion cover the single gate read, TX, extra tick,
 * RX, and alternating bias/temperature or VCC phase. No worker is scheduled.
 * Publish *result and advance phase only on whole-cycle success; on failure,
 * earlier device publications may remain. Hardware gating or unavailable TX
 * ERC completion returns nonsticky -EAGAIN without advancing the phase.
 * The owner must bound retries; uninitialized stock TX stack values are not
 * measurements. Existing acquisition errors stay sticky. This is not readiness.
 */
int hg1_seq_ddmi_cycle(struct hg1_seq_startup *start, const u8 *data, size_t size,
		      struct hg1_seq_ddmi_result *result);

#define RTL8290B_PARAMETER_BYTES 1566

struct hg1_seq_config_request {
	const u8 *data;
	size_t size;
	u8 loop_mode; /* Current software loop policy, not the new file or hardware. */
	bool calibrating;
};

struct hg1_seq_config_result {
	u8 parameters[RTL8290B_PARAMETER_BYTES]; /* New effective file on success. */
	u32 tx_power;
	u32 rx_power;
};

/*
 * Apply a complete replacement file after cold/post-cold preparation. The owner
 * must hold its sleepable lock, exclude calibration/all other optical services,
 * keep transmission inhibited and keep both inputs immutable until return.
 * File acquisition/validation of unit provenance happens before this call;
 * no filesystem, firmware request, worker or GPIO operation is provided here.
 *
 * Current TX patch, FSU cadence and RX-bound file policies remain latched, as
 * in stock reload. The owner's current software loop policy selects the laser
 * LUT action independently of the file's cold-start mode and hardware loop.
 * Cold calibration, FSU completion, cadence and DDMI phase are retained. ERC
 * observation may advance before a later failure. Busy hardware/calibration,
 * pending ERC and allocation failure return nonsticky errors before applying
 * file-derived settings. Allocation failure performs no I/O.
 *
 * Once application begins, every error is sticky. No gate/mask cleanup, rollback
 * or retry recovery is attempted; settings and earlier DDMI publications may
 * already have changed. Failure never publishes *result. On complete success
 * the owner must atomically adopt result->parameters for every later service,
 * under the same lock before releasing it or lifting transmission inhibition.
 * Output must be separate from the startup/request objects. It may alias an
 * input file: the helper owns a complete temporary snapshot until return.
 * This is not a live-reload owner, calibration command or readiness indication.
 */
int hg1_seq_config_refresh(struct hg1_seq_startup *start,
			   const u8 *active, size_t size,
			   const struct hg1_seq_config_request *request,
			   struct hg1_seq_config_result *result);

#endif
