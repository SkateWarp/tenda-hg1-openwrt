// SPDX-License-Identifier: GPL-2.0-only
/*
 * hg1_gpio_baseline_module.c - one-shot Linux kernel adapter that links
 * the accepted, unmodified hg1_gpio_baseline_seq.c helper (second object
 * of this composite module) to the HG1 (Tenda, RTL9602C) stopped optical
 * kernel.
 *
 * Diagnostic scope only: map the seven independently contracted register
 * words, run exactly one bounded helper call (at most one bit0-LOW DATA
 * request under the bit13-HIGH baseline, then the mandatory bit13-HIGH and
 * bit0-HIGH restoration), and print every preserved observation after
 * leaving the IRQ-off region. No optical start, no driver fix.
 *
 * Stopped-state preflight (attempted=1, running=0, error=-5, all three
 * software holds Y, autostart off, no fibre) is owned and verified by the
 * external supervisor before loading; the confirm_stopped parameter is an
 * additional operator gate, not a restatement of that verification.
 *
 * Exclusion limits: local_irq_save/restore around the single helper call
 * excludes maskable single-CPU software interleaving only (UP,
 * PREEMPT_NONE kernel). Hardware, DMA, NMI and electrical effects are not
 * excluded, and the optical driver's private BOSA lock is NOT held;
 * external preflight is not equivalent to holding that lock.
 *
 * Access: native readl/writel exactly as in the matching MIPS provider
 * (big-endian, no CONFIG_SWAP_IO_SPACE); no ioread32be and no endian
 * conversion. GPIO direction, selection and mux, BOSA/I2C, upstream
 * registers, flash, bootloader, activation, scheduling and optical
 * parameters are never touched.
 *
 * Residency: CONFIG_MODULE_UNLOAD is disabled, so init never returns 0.
 * Every path releases all mappings and returns either the helper's error
 * verbatim (an -EIO is never converted to success by a later HIGH final
 * state) or -ECANCELED after a clean helper run. Nominal 10/90 us waits
 * are request labels, not exact sample ages; DATA readback proves no
 * latch state, pad voltage or optical silence.
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/errno.h>
#include <linux/io.h>
#include <linux/irqflags.h>
#include <linux/delay.h>
#include <linux/smp.h>
#include <linux/string.h>
#include <linux/timekeeping.h>
#include <linux/of.h>

#include "hg1_gpio_baseline_seq.h"

/* RTL9602C ordinary register words from the checked adapter contract;
 * exactly these seven words are mapped, each one alone. */
#define HG1_GPIO_BASELINE_MODE_PHYS	0x1b023018UL
#define HG1_GPIO_BASELINE_DIR_PHYS	0x18003308UL
#define HG1_GPIO_BASELINE_DATA_PHYS	0x1800330cUL
#define HG1_GPIO_BASELINE_SELECT_PHYS	0x1b000048UL
#define HG1_GPIO_BASELINE_USCFG_PHYS	0x1b705014UL
#define HG1_GPIO_BASELINE_PROC_PHYS	0x1b705200UL
#define HG1_GPIO_BASELINE_GATE_PHYS	0x1bf020d8UL

#define HG1_GPIO_BASELINE_REG_BYTES	4UL

/* Supervisor gate (default false, no sysfs file). Load with
 * confirm_stopped=1 only after independently verifying the stopped
 * optical state named above. */
static bool confirm_stopped;
module_param(confirm_stopped, bool, 0000);
MODULE_PARM_DESC(confirm_stopped,
		 "bool, default 0: set to 1 to confirm the supervisor-verified stopped HG1 optical state (mandatory; no sysfs exposure)");

struct hg1_gpio_baseline_regs {
	void __iomem *mode;
	void __iomem *dir;
	void __iomem *data;
	void __iomem *select;
	void __iomem *uscfg;
	void __iomem *proc;
	void __iomem *gate;
};

struct hg1_gpio_baseline_map {
	const char *name;
	unsigned long phys;
	void __iomem **slot;
};

/* snapshot callback: one sequential native readl of each of the seven
 * fields, in struct order (mode, dir, data, select, uscfg, proc, gate);
 * every mapping was validated before the run. */
static int hg1_gpio_baseline_cb_snapshot(void *ctx,
					 struct hg1_gpio_baseline_state *out)
{
	struct hg1_gpio_baseline_regs *regs = ctx;

	out->mode = readl(regs->mode);
	out->dir = readl(regs->dir);
	out->data = readl(regs->data);
	out->select = readl(regs->select);
	out->uscfg = readl(regs->uscfg);
	out->proc = readl(regs->proc);
	out->gate = readl(regs->gate);
	return 0;
}

/* request callback: fresh single-bit DATA RMW, with the helper header's
 * sequential hardware guards enforced here:
 *  - accept ONLY (bit0,LOW), (bit13,HIGH), (bit0,HIGH); anything else is
 *    rejected with -EINVAL before any register access;
 *  - step 1: fresh DATA read (never a cached or saved word);
 *  - LOW request only: if that fresh read shows bit0 or bit13 no longer
 *    HIGH, refuse the write and return -EIO (never proceed knowingly);
 *  - HIGH cleanup requests are always attempted, whatever DATA shows;
 *  - steps 2-4: change only the requested bit in the fresh word, write
 *    DATA, immediately read DATA back.
 */
static int hg1_gpio_baseline_cb_request(void *ctx, unsigned int bit,
					int set, unsigned int *pre_data,
					unsigned int *readback)
{
	struct hg1_gpio_baseline_regs *regs = ctx;
	unsigned int fresh, mask, value;

	if (bit != HG1_GPIO_BASELINE_BIT0 &&
	    bit != HG1_GPIO_BASELINE_BIT13)
		return -EINVAL;
	if (set != 0 && set != 1)
		return -EINVAL;
	if (bit == HG1_GPIO_BASELINE_BIT13 && set != 1)
		return -EINVAL;

	fresh = readl(regs->data);
	*pre_data = fresh;

	if (bit == HG1_GPIO_BASELINE_BIT0 && set == 0 &&
	    (fresh & HG1_GPIO_BASELINE_CTRL_MASK) !=
	    HG1_GPIO_BASELINE_CTRL_MASK)
		return -EIO;

	mask = 1u << bit;
	value = set ? (fresh | mask) : (fresh & ~mask);
	writel(value, regs->data);
	*readback = readl(regs->data);
	return 0;
}

/* delay callback: only the helper's two constants are accepted; bounded,
 * non-sleeping udelay (safe inside the IRQ-off region). */
static int hg1_gpio_baseline_cb_delay_us(void *ctx, unsigned int us)
{
	if (us != HG1_GPIO_BASELINE_WAIT10_US &&
	    us != HG1_GPIO_BASELINE_WAIT90_US)
		return -EINVAL;
	udelay(us);
	return 0;
}

static const char *const hg1_gpio_baseline_stage_names[
		HG1_GPIO_BASELINE_STAGE_COUNT] = {
	[HG1_GPIO_BASELINE_STAGE_NONE]		= "NONE",
	[HG1_GPIO_BASELINE_STAGE_PRECHECK]	= "PRECHECK",
	[HG1_GPIO_BASELINE_STAGE_LOW0_PRE]	= "LOW0_PRE",
	[HG1_GPIO_BASELINE_STAGE_LOW0_REQ]	= "LOW0_REQ",
	[HG1_GPIO_BASELINE_STAGE_LOW0_POST]	= "LOW0_POST",
	[HG1_GPIO_BASELINE_STAGE_LOW0_WAIT10]	= "LOW0_WAIT10",
	[HG1_GPIO_BASELINE_STAGE_LOW0_WAIT100]	= "LOW0_WAIT100",
	[HG1_GPIO_BASELINE_STAGE_CLEAN13_PRE]	= "CLEAN13_PRE",
	[HG1_GPIO_BASELINE_STAGE_CLEAN13_REQ]	= "CLEAN13_REQ",
	[HG1_GPIO_BASELINE_STAGE_CLEAN13_POST]	= "CLEAN13_POST",
	[HG1_GPIO_BASELINE_STAGE_CLEAN0_PRE]	= "CLEAN0_PRE",
	[HG1_GPIO_BASELINE_STAGE_CLEAN0_REQ]	= "CLEAN0_REQ",
	[HG1_GPIO_BASELINE_STAGE_CLEAN0_POST]	= "CLEAN0_POST",
};

static bool hg1_gpio_baseline_stage_is_request(enum hg1_gpio_baseline_stage st)
{
	return st == HG1_GPIO_BASELINE_STAGE_LOW0_REQ ||
	       st == HG1_GPIO_BASELINE_STAGE_CLEAN13_REQ ||
	       st == HG1_GPIO_BASELINE_STAGE_CLEAN0_REQ;
}

/* Print the preserved result. Payload words are printed ONLY for valid
 * observations (state for snapshot stages, pre/readback DATA for request
 * stages); invalid payloads are never printed as samples. Guard masks
 * are printed for every captured stage, annotated as meaningless when
 * the callback failed. Called after IRQs are restored. */
static void hg1_gpio_baseline_report(
		const struct hg1_gpio_baseline_result *result,
		int helper_rc, u64 elapsed_ns)
{
	enum hg1_gpio_baseline_stage st;
	const struct hg1_gpio_baseline_obs *low;

	pr_info("hg1: helper call elapsed %llu ns (one ktime_get_mono_fast_ns interval; includes %u us of requested nominal waits, which are labels, not exact sample ages)\n",
		(unsigned long long)elapsed_ns, result->wait_requested_us);
	pr_info("hg1: payloads below are raw sequential observations only; DATA readback proves no latch state, pad voltage or optical silence\n");

	low = &result->obs[HG1_GPIO_BASELINE_STAGE_LOW0_REQ];
	if (low->stage == HG1_GPIO_BASELINE_STAGE_LOW0_REQ)
		pr_info("hg1: bit0-LOW request attempted: YES (LOW0_REQ cb_status=%d)\n",
			low->cb_status);
	else
		pr_info("hg1: bit0-LOW request attempted: NO (run stopped before the LOW request callback)\n");

	for (st = HG1_GPIO_BASELINE_STAGE_PRECHECK;
	     st < HG1_GPIO_BASELINE_STAGE_COUNT; st++) {
		const struct hg1_gpio_baseline_obs *o = &result->obs[st];
		const char *name = hg1_gpio_baseline_stage_names[st];
		const char *kind = hg1_gpio_baseline_stage_is_request(st) ?
				   "request" : "snapshot";

		if (o->stage == HG1_GPIO_BASELINE_STAGE_NONE) {
			pr_info("hg1: stage %u %-13s %-8s: not captured\n",
				(unsigned int)st, name, kind);
		} else if (!o->observed) {
			pr_info("hg1: stage %u %-13s %-8s: valid=0 cb_status=%d guard_fail=0x%04x (guard not meaningful; payload is not a sample and is not printed)\n",
				(unsigned int)st, name, kind,
				o->cb_status, o->guard_fail);
		} else if (hg1_gpio_baseline_stage_is_request(st)) {
			pr_info("hg1: stage %u %-13s %-8s: valid=1 cb_status=%d guard_fail=0x%04x pre_data=0x%08x readback=0x%08x\n",
				(unsigned int)st, name, kind,
				o->cb_status, o->guard_fail,
				o->req_pre_data, o->req_readback);
		} else {
			pr_info("hg1: stage %u %-13s %-8s: valid=1 cb_status=%d guard_fail=0x%04x state: mode=0x%08x dir=0x%08x data=0x%08x select=0x%08x uscfg=0x%08x proc=0x%08x gate=0x%08x\n",
				(unsigned int)st, name, kind,
				o->cb_status, o->guard_fail,
				o->state.mode, o->state.dir,
				o->state.data, o->state.select,
				o->state.uscfg, o->state.proc,
				o->state.gate);
		}
	}

	if (helper_rc != 0)
		pr_err("hg1: helper result=%d main_status=%d cleanup_status=%d (first errors preserved; a final HIGH state is not success)\n",
		       helper_rc, result->main_status,
		       result->cleanup_status);
	else
		pr_info("hg1: helper result=0 main_status=0 cleanup_status=0 (clean)\n");
}

/* Release every mapping; safe on partially mapped structs, and it clears
 * the slots so nothing can be released twice. */
static void hg1_gpio_baseline_unmap_all(struct hg1_gpio_baseline_regs *regs)
{
	void __iomem **slot[] = {
		&regs->mode, &regs->dir, &regs->data, &regs->select,
		&regs->uscfg, &regs->proc, &regs->gate,
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(slot); i++) {
		if (*slot[i]) {
			iounmap(*slot[i]);
			*slot[i] = NULL;
		}
	}
}

static int __init hg1_gpio_baseline_module_init(void)
{
	struct hg1_gpio_baseline_regs regs;
	struct hg1_gpio_baseline_ops ops = {
		.ctx = &regs,
		.snapshot = hg1_gpio_baseline_cb_snapshot,
		.request = hg1_gpio_baseline_cb_request,
		.delay_us = hg1_gpio_baseline_cb_delay_us,
	};
	struct hg1_gpio_baseline_result result;
	struct hg1_gpio_baseline_map maps[] = {
		{ "mode",   HG1_GPIO_BASELINE_MODE_PHYS,   &regs.mode },
		{ "dir",    HG1_GPIO_BASELINE_DIR_PHYS,    &regs.dir },
		{ "data",   HG1_GPIO_BASELINE_DATA_PHYS,   &regs.data },
		{ "select", HG1_GPIO_BASELINE_SELECT_PHYS, &regs.select },
		{ "uscfg",  HG1_GPIO_BASELINE_USCFG_PHYS,  &regs.uscfg },
		{ "proc",   HG1_GPIO_BASELINE_PROC_PHYS,   &regs.proc },
		{ "gate",   HG1_GPIO_BASELINE_GATE_PHYS,   &regs.gate },
	};
	unsigned long irq_flags;
	u64 t0, t1, elapsed_ns;
	unsigned int i;
	int rc, ret;

	if (!of_machine_is_compatible("tenda,hg1")) {
		pr_err("hg1: refusing: machine is not tenda,hg1\n");
		return -ENODEV;
	}
	if (IS_ENABLED(CONFIG_SMP) || num_online_cpus() != 1) {
		pr_err("hg1: refusing: SMP kernel or more than one online CPU\n");
		return -EINVAL;
	}
	if (!confirm_stopped) {
		pr_err("hg1: refusing: load with confirm_stopped=1 after the supervisor verifies the stopped optical state\n");
		return -EPERM;
	}

	memset(&regs, 0, sizeof(regs));

	/* Map and check every needed register word before any observation
	 * or mutation; all mapping and checking stays outside the IRQ-off
	 * region. */
	for (i = 0; i < ARRAY_SIZE(maps); i++) {
		*maps[i].slot = ioremap(maps[i].phys,
					HG1_GPIO_BASELINE_REG_BYTES);
		if (!*maps[i].slot) {
			pr_err("hg1: refusing: ioremap of %s (phys 0x%08lx) failed\n",
			       maps[i].name, maps[i].phys);
			hg1_gpio_baseline_unmap_all(&regs);
			return -ENOMEM;
		}
	}

	pr_info("hg1: preflight passed (tenda,hg1, single CPU, confirm_stopped set); seven register words mapped and checked; one bounded helper call follows\n");

	/* One finite helper call with local IRQs off. Nothing in this
	 * region prints, sleeps, allocates or maps: the helper and the
	 * callbacks use only readl/writel/udelay. The exported NMI-safe
	 * monotonic fast clock brackets the call to measure its duration. */
	local_irq_save(irq_flags);
	t0 = ktime_get_mono_fast_ns();
	rc = hg1_gpio_baseline_run(&ops, &result);
	t1 = ktime_get_mono_fast_ns();
	local_irq_restore(irq_flags);
	elapsed_ns = t1 - t0;

	/* Every exit path releases all mappings. */
	hg1_gpio_baseline_unmap_all(&regs);

	hg1_gpio_baseline_report(&result, rc, elapsed_ns);

	/* Never return 0 (CONFIG_MODULE_UNLOAD is disabled): return the
	 * helper's error verbatim (never converting -EIO into success
	 * because the final state reads HIGH), or -ECANCELED after a clean
	 * helper run. */
	ret = rc != 0 ? rc : -ECANCELED;
	pr_info("hg1: module init returning %d (nonzero by design; helper result is reported separately above)\n",
		ret);
	return ret;
}

module_init(hg1_gpio_baseline_module_init);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("HG1 RTL9602C stopped-kernel GPIO0-low baseline diagnostic: one bounded LOW request with mandatory HIGH restoration from a never-resident one-shot module");
