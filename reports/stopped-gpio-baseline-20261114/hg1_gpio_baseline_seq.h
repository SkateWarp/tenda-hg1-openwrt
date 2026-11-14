/* SPDX-License-Identifier: GPL-2.0-only */
/* hg1_gpio_baseline_seq.h - HG1 GPIO0-low baseline sequencing helper.
 *
 * Pure C sequencing core, shared VERBATIM by the kernel adapter and the
 * native/MIPS test adapter: no kernel types, no mutable global state, no
 * dynamic allocation, no logging. All hardware access belongs to the
 * adapter via the callbacks in struct hg1_gpio_baseline_ops.
 *
 * Scope (fixed): exactly ONE bit0-low DATA request under the current
 * bit13-high baseline, then mandatory restoration in order bit13-high,
 * bit0-high. No bit13-low request, no I2C, no cold replay, no activation,
 * no production change.
 *
 * Evidence rules (do not weaken in any report):
 * - Every register read is sequential; separate snapshots are NOT
 *   mutually consistent and NOT atomic hardware state.
 * - The adapter holds local IRQs off around one bounded run; that
 *   excludes maskable single-CPU software interleaving only. Hardware,
 *   DMA and NMI changes are NOT excluded, and bosa_lock is NOT held.
 * - Requested busy waits total at most WAIT_TOTAL_US (100 us). Actual
 *   elapsed time is longer, is measured by the adapter, and no
 *   electrical timing is asserted here.
 * - Cross-bit retention seen across an RMW is an observation, not
 *   evidence that other bits are writable.
 *
 * The kernel adapter (a separate, later stage) verifies the matching UP
 * kernel, measures duration, releases its mappings and returns
 * -ECANCELED on a clean diagnosis; none of that is implemented here.
 */
#ifndef HG1_GPIO_BASELINE_SEQ_H
#define HG1_GPIO_BASELINE_SEQ_H

/* Fixed expectations for this unit; MODE is deliberately NOT a
 * run-time parameter. */
#define HG1_GPIO_BASELINE_MODE_REQUIRED		0x01024040u
#define HG1_GPIO_BASELINE_USCFG_REQUIRED	(1u << 3)	/* == 8 */
#define HG1_GPIO_BASELINE_BIT0			0u	/* GPIO0 index */
#define HG1_GPIO_BASELINE_BIT13			13u	/* GPIO13 index */
#define HG1_GPIO_BASELINE_BIT0_MASK		(1u << HG1_GPIO_BASELINE_BIT0)
#define HG1_GPIO_BASELINE_BIT13_MASK		(1u << HG1_GPIO_BASELINE_BIT13)
#define HG1_GPIO_BASELINE_CTRL_MASK \
	(HG1_GPIO_BASELINE_BIT0_MASK | HG1_GPIO_BASELINE_BIT13_MASK)
#define HG1_GPIO_BASELINE_WAIT10_US		10u
#define HG1_GPIO_BASELINE_WAIT90_US		90u
#define HG1_GPIO_BASELINE_WAIT_TOTAL_US \
	(HG1_GPIO_BASELINE_WAIT10_US + HG1_GPIO_BASELINE_WAIT90_US)

/* guard_fail bits: a set bit means that guard FAILED at that obs.
 * guard_fail == 0 means "every guard evaluated at this stage passed",
 * NOT "every guard passed": request stages can evaluate only DATA-bit
 * guards (other registers are not readable inside the DATA RMW
 * callback); the snapshots immediately before/after evaluate them.
 * A DATA bit that is not REQUIRED at a stage (see the stage tags
 * below) is never evaluated there and never sets its guard bit. */
#define HG1_GPIO_BASELINE_GUARD_MODE		0x0001u
#define HG1_GPIO_BASELINE_GUARD_SELECT		0x0002u
#define HG1_GPIO_BASELINE_GUARD_DIR		0x0004u
#define HG1_GPIO_BASELINE_GUARD_USCFG		0x0008u
#define HG1_GPIO_BASELINE_GUARD_PROC		0x0010u	/* bit0 must be clear */
#define HG1_GPIO_BASELINE_GUARD_GATE		0x0020u	/* bit0 must be clear */
#define HG1_GPIO_BASELINE_GUARD_DATA0		0x0040u	/* snapshot DATA bit0 */
#define HG1_GPIO_BASELINE_GUARD_DATA13		0x0080u	/* snapshot DATA bit13 */
#define HG1_GPIO_BASELINE_GUARD_REQPRE0		0x0100u	/* RMW fresh read bit0 */
#define HG1_GPIO_BASELINE_GUARD_REQPRE13	0x0200u
#define HG1_GPIO_BASELINE_GUARD_REQPOST0	0x0400u	/* RMW readback bit0 */
#define HG1_GPIO_BASELINE_GUARD_REQPOST13	0x0800u

/* Stage identities: one result slot per stage, written at most once per
 * run (immutable once captured); NONE marks a never-captured slot.
 * Tags give the required DATA (bit0,bit13) levels evaluated at that
 * stage: "1"/"0" = that level is required, "-" = observed but NOT
 * required there (never a guard failure). Request stages check the
 * fresh pre-read, then the readback. Register guards are evaluated at
 * every snapshot stage. Cleanup does NOT assume GPIO0 is LOW: the LOW
 * request may have been refused or ineffective, so bit0 is
 * unconstrained until the CLEAN0 request restores it. */
enum hg1_gpio_baseline_stage {
	HG1_GPIO_BASELINE_STAGE_NONE = 0,
	HG1_GPIO_BASELINE_STAGE_PRECHECK,	/* snap (1,1); refusal gate */
	HG1_GPIO_BASELINE_STAGE_LOW0_PRE,	/* snap (1,1) */
	HG1_GPIO_BASELINE_STAGE_LOW0_REQ,	/* req (1,1)->(0,1) */
	HG1_GPIO_BASELINE_STAGE_LOW0_POST,	/* snap (0,1) */
	HG1_GPIO_BASELINE_STAGE_LOW0_WAIT10,	/* snap (0,1) after 10us */
	HG1_GPIO_BASELINE_STAGE_LOW0_WAIT100,	/* snap (0,1) after +90us */
	HG1_GPIO_BASELINE_STAGE_CLEAN13_PRE,	/* snap (-,-) */
	HG1_GPIO_BASELINE_STAGE_CLEAN13_REQ,	/* req (-,-)->(-,1) */
	HG1_GPIO_BASELINE_STAGE_CLEAN13_POST,	/* snap (-,1) */
	HG1_GPIO_BASELINE_STAGE_CLEAN0_PRE,	/* snap (-,1) */
	HG1_GPIO_BASELINE_STAGE_CLEAN0_REQ,	/* req (-,1)->(1,1) */
	HG1_GPIO_BASELINE_STAGE_CLEAN0_POST,	/* snap (1,1); final verify */
	HG1_GPIO_BASELINE_STAGE_COUNT
};

/* Full control snapshot, filled by one sequential adapter read pass. */
struct hg1_gpio_baseline_state {
	unsigned int mode;	/* must equal MODE_REQUIRED exactly */
	unsigned int dir;	/* bits 0|13 must both be set */
	unsigned int data;	/* GPIO DATA */
	unsigned int select;	/* bits 0|13 must both be set */
	unsigned int uscfg;	/* must equal USCFG_REQUIRED exactly */
	unsigned int proc;	/* bit0 must be clear */
	unsigned int gate;	/* PI gate (upstream); bit0 must be clear */
};

/* One preserved observation. stage is written once at capture and never
 * rewritten. The payload is a physical sample ONLY when observed == 1:
 * state for snapshot stages, req_pre_data/req_readback for request
 * stages. When observed == 0 the payload is NOT a sample; never
 * interpret it, including its zeros. cb_status preserves the callback
 * return and is 0 iff observed == 1. */
struct hg1_gpio_baseline_obs {
	enum hg1_gpio_baseline_stage stage;
	unsigned int observed;
	int cb_status;
	unsigned int guard_fail;	/* meaningful only when observed */
	struct hg1_gpio_baseline_state state;
	unsigned int req_pre_data;	/* DATA fresh-read inside the RMW */
	unsigned int req_readback;	/* DATA immediate readback */
};

struct hg1_gpio_baseline_result {
	/* Indexed by stage identity; obs[STAGE_NONE] is never captured. */
	struct hg1_gpio_baseline_obs obs[HG1_GPIO_BASELINE_STAGE_COUNT];
	int main_status;	/* first baseline-path error; 0 = clean */
	int cleanup_status;	/* first cleanup-path error; 0 = clean */
	unsigned int wait_requested_us;	/* us actually requested from
					   delay_us (issued calls, success
					   or not); NOT elapsed time */
};

struct hg1_gpio_baseline_ops {
	void *ctx;	/* opaque; never dereferenced here */
	/* Sequentially read each register once, in struct order; read-only.
	 * Return 0 only if every field was read. */
	int (*snapshot)(void *ctx, struct hg1_gpio_baseline_state *out);
	/* Fresh single-bit DATA RMW, exactly:
	 *  1. read DATA -> *pre_data (fresh value; NEVER a cached or
	 *     previously observed word),
	 *  2. modify ONLY bit `bit` (mask 1u << bit) to level `set`
	 *     (0 = low, 1 = high); never write a whole saved word,
	 *  3. write DATA,
	 *  4. immediately read DATA -> *readback.
	 * MUST reject any (bit,set) other than (0,0), (13,1), (0,1) with an
	 * error and no write. For the LOW request (0,0) ONLY: if the fresh
	 * pre-read shows bit0 or bit13 not HIGH, the backend MUST refuse
	 * the write and return -EIO; it must never proceed knowingly with
	 * that newly observed failed precondition. The HIGH requests
	 * (13,1) and (0,1) MUST always be attempted regardless of observed
	 * levels. Return 0 only if all four steps completed; any error
	 * return invalidates the whole observation (observed == 0). */
	int (*request)(void *ctx, unsigned int bit, int set,
		       unsigned int *pre_data, unsigned int *readback);
	/* Bounded busy (non-sleeping) delay of `us`; return 0 or error. */
	int (*delay_us)(void *ctx, unsigned int us);
};

/* Run the bounded baseline sequence. Returns -EINVAL for invalid
 * ops/result pointers; a non-NULL result is zero-initialized first and
 * records main_status = -EINVAL for invalid ops; no callbacks run.
 * Else returns the first main error, else the first cleanup error,
 * else 0. Restoration is owed only once the LOW0 request callback has
 * been attempted: a PRECHECK or LOW0_PRE failure returns the main
 * error directly, with no cleanup writes. No retries: every stage is
 * attempted at most once. */
int hg1_gpio_baseline_run(const struct hg1_gpio_baseline_ops *ops,
			  struct hg1_gpio_baseline_result *result);

#endif /* HG1_GPIO_BASELINE_SEQ_H */
