/* SPDX-License-Identifier: GPL-2.0-only */
/* hg1_gpio_baseline_seq.c - pure sequencing core; contract in header.
 * No hardware access, no mutable globals, no allocation, no logging,
 * no retries. */
#include "hg1_gpio_baseline_seq.h"

#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/stddef.h>
#else
#include <errno.h>
#include <stddef.h>
/* Host errno values used here (EINVAL, EIO) match the kernel's. */
#endif

/* Constant all-zero template; avoids <string.h> on both targets. */
static const struct hg1_gpio_baseline_result hg1_gpio_baseline_zero;

/* Required-DATA-bit checks on a DATA word: exp_mask selects which of
 * bit0/bit13 are REQUIRED at this stage (intersected with CTRL_MASK);
 * each required bit must equal its level in exp_value. A bit not in
 * exp_mask is observed but never raises a guard: a stage can require
 * both bits, only bit13, or no DATA level at all. fail0/fail13 select
 * which guard bits to raise for a violated bit0/bit13. */
static unsigned int hg1_gpio_baseline_data_guard(unsigned int data,
						 unsigned int exp_mask,
						 unsigned int exp_value,
						 unsigned int fail0,
						 unsigned int fail13)
{
	unsigned int fail = 0u;
	unsigned int diff;

	diff = (data ^ exp_value) & exp_mask & HG1_GPIO_BASELINE_CTRL_MASK;
	if (diff & HG1_GPIO_BASELINE_BIT0_MASK)
		fail |= fail0;
	if (diff & HG1_GPIO_BASELINE_BIT13_MASK)
		fail |= fail13;
	return fail;
}

/* Register guards evaluated at every full snapshot. */
static unsigned int hg1_gpio_baseline_state_guard(
		const struct hg1_gpio_baseline_state *s)
{
	unsigned int fail = 0u;

	if (s->mode != HG1_GPIO_BASELINE_MODE_REQUIRED)
		fail |= HG1_GPIO_BASELINE_GUARD_MODE;
	if ((s->select & HG1_GPIO_BASELINE_CTRL_MASK) !=
	    HG1_GPIO_BASELINE_CTRL_MASK)
		fail |= HG1_GPIO_BASELINE_GUARD_SELECT;
	if ((s->dir & HG1_GPIO_BASELINE_CTRL_MASK) !=
	    HG1_GPIO_BASELINE_CTRL_MASK)
		fail |= HG1_GPIO_BASELINE_GUARD_DIR;
	if (s->uscfg != HG1_GPIO_BASELINE_USCFG_REQUIRED)
		fail |= HG1_GPIO_BASELINE_GUARD_USCFG;
	if (s->proc & HG1_GPIO_BASELINE_BIT0_MASK)
		fail |= HG1_GPIO_BASELINE_GUARD_PROC;
	if (s->gate & HG1_GPIO_BASELINE_BIT0_MASK)
		fail |= HG1_GPIO_BASELINE_GUARD_GATE;
	return fail;
}

/* Capture one full-snapshot observation into its own slot. exp_mask/
 * exp_value are this stage's REQUIRED DATA bits/levels (mask 0 = DATA
 * observed but no level required). Returns 0 iff the callback
 * succeeded AND every guard evaluated here passed; else the preserved
 * callback error, or -EIO for a guard failure. */
static int hg1_gpio_baseline_snap(const struct hg1_gpio_baseline_ops *ops,
				  struct hg1_gpio_baseline_result *r,
				  enum hg1_gpio_baseline_stage st,
				  unsigned int exp_mask,
				  unsigned int exp_value)
{
	struct hg1_gpio_baseline_obs *o = &r->obs[st];

	o->stage = st;		/* written once; never rewritten */
	o->cb_status = ops->snapshot(ops->ctx, &o->state);
	if (o->cb_status != 0) {
		o->observed = 0u;	/* state is NOT a sample */
		return o->cb_status;
	}
	o->observed = 1u;
	o->guard_fail = hg1_gpio_baseline_state_guard(&o->state);
	o->guard_fail |= hg1_gpio_baseline_data_guard(o->state.data,
			exp_mask, exp_value,
			HG1_GPIO_BASELINE_GUARD_DATA0,
			HG1_GPIO_BASELINE_GUARD_DATA13);
	return o->guard_fail != 0u ? -EIO : 0;
}

/* Capture one fresh-RMW request observation. pre_mask/pre_value and
 * post_mask/post_value are the REQUIRED DATA bits/levels for the fresh
 * pre-read and the readback (mask 0 = no DATA level requirement
 * there). The pre-write fresh read cannot be inspected before the
 * write (the write happens inside the callback): the backend contract
 * makes the LOW backend refuse a failed fresh precondition itself, and
 * a misbehaving backend is still flagged here after the callback
 * returns. Returns 0 iff the callback succeeded AND every evaluated
 * DATA-bit guard passed. */
static int hg1_gpio_baseline_req(const struct hg1_gpio_baseline_ops *ops,
				 struct hg1_gpio_baseline_result *r,
				 enum hg1_gpio_baseline_stage st,
				 unsigned int bit, int set,
				 unsigned int pre_mask,
				 unsigned int pre_value,
				 unsigned int post_mask,
				 unsigned int post_value)
{
	struct hg1_gpio_baseline_obs *o = &r->obs[st];

	o->stage = st;		/* written once; never rewritten */
	o->cb_status = ops->request(ops->ctx, bit, set,
				    &o->req_pre_data, &o->req_readback);
	if (o->cb_status != 0) {
		o->observed = 0u;	/* req_* are NOT samples */
		return o->cb_status;
	}
	o->observed = 1u;
	o->guard_fail = hg1_gpio_baseline_data_guard(o->req_pre_data,
			pre_mask, pre_value,
			HG1_GPIO_BASELINE_GUARD_REQPRE0,
			HG1_GPIO_BASELINE_GUARD_REQPRE13);
	o->guard_fail |= hg1_gpio_baseline_data_guard(o->req_readback,
			post_mask, post_value,
			HG1_GPIO_BASELINE_GUARD_REQPOST0,
			HG1_GPIO_BASELINE_GUARD_REQPOST13);
	return o->guard_fail != 0u ? -EIO : 0;
}

int hg1_gpio_baseline_run(const struct hg1_gpio_baseline_ops *ops,
			  struct hg1_gpio_baseline_result *result)
{
	int rc;

	if (result == NULL)
		return -EINVAL;		/* no memory access, no callbacks */
	*result = hg1_gpio_baseline_zero;	/* all stages NONE, 0 validity */
	if (ops == NULL || ops->snapshot == NULL || ops->request == NULL ||
	    ops->delay_us == NULL) {
		result->main_status = -EINVAL;
		return -EINVAL;		/* result initialized; no callbacks */
	}

	/* Refusal gates: on any failure at PRECHECK or LOW0_PRE no DATA
	 * write has been attempted, so nothing is owed. Record the first
	 * main error and return directly: zero DATA writes, no cleanup, no
	 * further observations (preconditions may fail between the two
	 * snapshots). */
	rc = hg1_gpio_baseline_snap(ops, result,
			HG1_GPIO_BASELINE_STAGE_PRECHECK,
			HG1_GPIO_BASELINE_CTRL_MASK,
			HG1_GPIO_BASELINE_CTRL_MASK);
	if (rc != 0) {
		result->main_status = rc;
		return rc;
	}

	rc = hg1_gpio_baseline_snap(ops, result,
			HG1_GPIO_BASELINE_STAGE_LOW0_PRE,
			HG1_GPIO_BASELINE_CTRL_MASK,
			HG1_GPIO_BASELINE_CTRL_MASK);
	if (rc != 0) {
		result->main_status = rc;
		return rc;	/* no mutation attempted: no cleanup owed */
	}

	/* Baseline: exactly one bit0-low request. The moment this request
	 * callback is ATTEMPTED the run owes restoration (an attempted
	 * callback may already have written, even when it returns an
	 * error), so every failure below keeps the FIRST main error, skips
	 * the remaining baseline observations (never retried) and restores
	 * to end with both bits high. */
	rc = hg1_gpio_baseline_req(ops, result,
			HG1_GPIO_BASELINE_STAGE_LOW0_REQ,
			HG1_GPIO_BASELINE_BIT0, 0,
			/* fresh pre-read: both HIGH */
			HG1_GPIO_BASELINE_CTRL_MASK,
			HG1_GPIO_BASELINE_CTRL_MASK,
			/* readback: bit0 LOW, bit13 HIGH */
			HG1_GPIO_BASELINE_CTRL_MASK,
			HG1_GPIO_BASELINE_BIT13_MASK);
	if (rc != 0) {
		result->main_status = rc;
		goto cleanup;
	}

	rc = hg1_gpio_baseline_snap(ops, result,
			HG1_GPIO_BASELINE_STAGE_LOW0_POST,
			HG1_GPIO_BASELINE_CTRL_MASK,
			HG1_GPIO_BASELINE_BIT13_MASK);
	if (rc != 0) {
		result->main_status = rc;
		goto cleanup;
	}

	/* Nominal 10 us then 90 us (100 us requested in total; actual time
	 * is longer and no electrical timing is asserted). A failed wait or
	 * sample aborts the remaining waits and observations. */
	result->wait_requested_us += HG1_GPIO_BASELINE_WAIT10_US;
	rc = ops->delay_us(ops->ctx, HG1_GPIO_BASELINE_WAIT10_US);
	if (rc != 0) {
		result->main_status = rc;
		goto cleanup;
	}

	rc = hg1_gpio_baseline_snap(ops, result,
			HG1_GPIO_BASELINE_STAGE_LOW0_WAIT10,
			HG1_GPIO_BASELINE_CTRL_MASK,
			HG1_GPIO_BASELINE_BIT13_MASK);
	if (rc != 0) {
		result->main_status = rc;
		goto cleanup;
	}

	result->wait_requested_us += HG1_GPIO_BASELINE_WAIT90_US;
	rc = ops->delay_us(ops->ctx, HG1_GPIO_BASELINE_WAIT90_US);
	if (rc != 0) {
		result->main_status = rc;
		goto cleanup;
	}

	rc = hg1_gpio_baseline_snap(ops, result,
			HG1_GPIO_BASELINE_STAGE_LOW0_WAIT100,
			HG1_GPIO_BASELINE_CTRL_MASK,
			HG1_GPIO_BASELINE_BIT13_MASK);
	if (rc != 0) {
		result->main_status = rc;
		goto cleanup;
	}
	/* main_status stays 0: every baseline observation passed. */

cleanup:
	/* Mandatory restoration, in order bit13-high then bit0-high, with
	 * full snapshots around both mutating boundaries. ALWAYS attempt
	 * both requests and every surrounding snapshot, even after an
	 * earlier cleanup request or sample failed; each is attempted
	 * exactly once. Keep only the FIRST cleanup failure, even if the
	 * final state later looks restored: a clean final snapshot is NOT
	 * proof that the intermediate requests or guards succeeded.
	 *
	 * GPIO0 is NOT assumed LOW here: the LOW request may have been
	 * refused by the backend or written without effect, so bit0 may
	 * legitimately already be HIGH. Only bit13-high is required until
	 * the CLEAN0 request; its readback and CLEAN0_POST then require
	 * both bits HIGH. */
	rc = hg1_gpio_baseline_snap(ops, result,
			HG1_GPIO_BASELINE_STAGE_CLEAN13_PRE,
			0u, 0u);	/* invariants only; no required DATA level */
	if (rc != 0 && result->cleanup_status == 0)
		result->cleanup_status = rc;

	rc = hg1_gpio_baseline_req(ops, result,
			HG1_GPIO_BASELINE_STAGE_CLEAN13_REQ,
			HG1_GPIO_BASELINE_BIT13, 1,
			/* pre: no required DATA level */
			0u, 0u,
			/* readback: bit13 HIGH required, bit0 free */
			HG1_GPIO_BASELINE_BIT13_MASK,
			HG1_GPIO_BASELINE_BIT13_MASK);
	if (rc != 0 && result->cleanup_status == 0)
		result->cleanup_status = rc;

	rc = hg1_gpio_baseline_snap(ops, result,
			HG1_GPIO_BASELINE_STAGE_CLEAN13_POST,
			HG1_GPIO_BASELINE_BIT13_MASK,
			HG1_GPIO_BASELINE_BIT13_MASK);
	if (rc != 0 && result->cleanup_status == 0)
		result->cleanup_status = rc;

	rc = hg1_gpio_baseline_snap(ops, result,
			HG1_GPIO_BASELINE_STAGE_CLEAN0_PRE,
			HG1_GPIO_BASELINE_BIT13_MASK,
			HG1_GPIO_BASELINE_BIT13_MASK);
	if (rc != 0 && result->cleanup_status == 0)
		result->cleanup_status = rc;

	rc = hg1_gpio_baseline_req(ops, result,
			HG1_GPIO_BASELINE_STAGE_CLEAN0_REQ,
			HG1_GPIO_BASELINE_BIT0, 1,
			/* pre: bit13 HIGH required, bit0 free */
			HG1_GPIO_BASELINE_BIT13_MASK,
			HG1_GPIO_BASELINE_BIT13_MASK,
			/* readback: both HIGH */
			HG1_GPIO_BASELINE_CTRL_MASK,
			HG1_GPIO_BASELINE_CTRL_MASK);
	if (rc != 0 && result->cleanup_status == 0)
		result->cleanup_status = rc;

	/* Final verification: both DATA bits HIGH plus every register
	 * guard. */
	rc = hg1_gpio_baseline_snap(ops, result,
			HG1_GPIO_BASELINE_STAGE_CLEAN0_POST,
			HG1_GPIO_BASELINE_CTRL_MASK,
			HG1_GPIO_BASELINE_CTRL_MASK);
	if (rc != 0 && result->cleanup_status == 0)
		result->cleanup_status = rc;

	return result->main_status != 0 ? result->main_status
					: result->cleanup_status;
}
