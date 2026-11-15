// SPDX-License-Identifier: GPL-2.0-or-later
/* The OMCI lock protects the model and switch ownership. The optical lock
 * serializes process-context time updates with stop and detach.
 */
#if defined(CONFIG_LUNA_HG1_OPTICS) && defined(CONFIG_OLT_HUAWEI)

#include <linux/timekeeping.h>
#include "gpon_omci_huawei.h"
#include "rtl9602c_uni_qos.h"

#define HG1_HUAWEI_UNI		0x0101
#define HG1_HUAWEI_GE_PORT	1

enum hg1_clock_state {
	HG1_CLOCK_DISABLED,
	HG1_CLOCK_WAITING,
	HG1_CLOCK_PENDING,
	HG1_CLOCK_UPDATED,
	HG1_CLOCK_FAILED,
};

static struct {
	struct omci_huawei mib;
	struct rtl9602c_uni_qos qos;
	struct timespec64 time;
	enum hg1_clock_state clock;
	int qos_error;
	int clock_error;
	bool available;
	bool clock_allowed;
	bool quarantined;
	bool restore_qos;
} hg1_huawei;

static bool hg1_huawei_available(void)
{
	lockdep_assert_held(&bosa_lock);
	return hg1_huawei.available;
}

static bool hg1_huawei_failed(void)
{
	return READ_ONCE(hg1_huawei.quarantined);
}

static void hg1_huawei_cancel_clock_locked(void)
{
	lockdep_assert_held(&luna_omci_lock);
	hg1_huawei.clock = hg1_huawei.clock_allowed ? HG1_CLOCK_WAITING : HG1_CLOCK_DISABLED;
	hg1_huawei.clock_error = 0;
}

static void hg1_huawei_work_fn(struct work_struct *work)
{
	struct timespec64 time;
	unsigned long flags;
	bool apply;
	int ret;

	mutex_lock(&bosa_lock);
	if (hg1_huawei_failed() && luna_hg1_optics_ready) {
		hg1_optics_stop_locked(-EUCLEAN);
		goto out;
	}

	spin_lock_irqsave(&luna_omci_lock, flags);
	apply = hg1_huawei.clock == HG1_CLOCK_PENDING && hg1_huawei.clock_allowed &&
		luna_omci.onu && luna_omci.onu->farend == OMCI_FAREND_HUAWEI &&
		luna_activation_ready && !luna_stopping;
	time = hg1_huawei.time;
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	if (!apply)
		goto out;

	ret = do_settimeofday64(&time);
	spin_lock_irqsave(&luna_omci_lock, flags);
	/* New requests and MIB Reset can arrive while the system clock changes. */
	if (hg1_huawei.clock == HG1_CLOCK_PENDING &&
	    timespec64_equal(&time, &hg1_huawei.time)) {
		hg1_huawei.clock = ret ? HG1_CLOCK_FAILED : HG1_CLOCK_UPDATED;
		hg1_huawei.clock_error = ret;
	}
	spin_unlock_irqrestore(&luna_omci_lock, flags);
out:
	mutex_unlock(&bosa_lock);
}
static DECLARE_WORK(hg1_huawei_work, hg1_huawei_work_fn);

static void hg1_huawei_quarantine_locked(void)
{
	lockdep_assert_held(&luna_omci_lock);
	WRITE_ONCE(hg1_huawei.quarantined, true);
	WRITE_ONCE(luna_data_admitted, false);
	schedule_work(&hg1_huawei_work);
}

static bool hg1_huawei_apply(void *context, const struct omci_huawei_update *update)
{
	bool clock = update->set_date && hg1_huawei.clock_allowed;
	const struct omci_huawei_date *date = &update->date;
	struct timespec64 time = {};
	int ret;

	lockdep_assert_held(&luna_omci_lock);
	if (!hg1_huawei.available || !luna_activation_ready || hg1_huawei_failed())
		return false;
	if (clock) {
		time.tv_sec = mktime64(date->year, date->month, date->day,
				      date->hour, date->minute, 0);
		if (!timespec64_valid_settod(&time) || time.tv_sec < ktime_get_seconds())
			return false;
	}
	if (update->set_qos) {
		if (update->qos.uni != HG1_HUAWEI_UNI)
			return false;
		ret = rtl9602c_uni_qos_apply(&hg1_huawei.qos, &sw_io,
					     HG1_HUAWEI_GE_PORT, &update->qos);
		hg1_huawei.qos_error = ret;
		if (ret == -EUCLEAN)
			hg1_huawei_quarantine_locked();
		if (ret)
			return false;
	}
	if (clock) {
		hg1_huawei.time = time;
		hg1_huawei.clock = HG1_CLOCK_PENDING;
		hg1_huawei.clock_error = 0;
		schedule_work(&hg1_huawei_work);
	}
	return true;
}

static const struct omci_huawei_apply hg1_huawei_ops = {
	.update = hg1_huawei_apply,
};

static void hg1_huawei_attach_locked(struct omci_onu *onu)
{
	lockdep_assert_held(&luna_omci_lock);
	/* The HG1's only socket uses the RTL9602C GE port. Controls for
	 * other board layouts are not supplied by this adapter.
	 */
	if (hg1_huawei.available || !luna_hg1 || !swcore_base || onu->pptp_eth_uni.n != 1 ||
	    onu->pptp_eth_uni.inst[0] != HG1_HUAWEI_UNI || !onu->cap.dsq_n ||
	    onu->cap.dsq_port[0] != HG1_HUAWEI_UNI)
		return;

	hg1_huawei.available = true;
	hg1_huawei_cancel_clock_locked();
	omci_onu_attach_huawei(onu, &hg1_huawei.mib, &hg1_huawei_ops);
}

static int hg1_huawei_release_locked(void)
{
	const struct omci_huawei_qos release = { .uni = HG1_HUAWEI_UNI };
	int ret;

	lockdep_assert_held(&luna_omci_lock);
	if (hg1_huawei_failed())
		return -EUCLEAN;
	if (!hg1_huawei.qos.active)
		return 0;
	ret = rtl9602c_uni_qos_apply(&hg1_huawei.qos, &sw_io, HG1_HUAWEI_GE_PORT, &release);
	hg1_huawei.qos_error = ret;
	if (ret == -EUCLEAN)
		WRITE_ONCE(hg1_huawei.quarantined, true);
	return ret;
}

static void hg1_huawei_detach_locked(void)
{
	int ret = hg1_huawei_release_locked();

	hg1_huawei_cancel_clock_locked();
	if (ret)
		pr_err("luna-gpon: switch QoS release failed during detach: %d\n", ret);
	hg1_huawei.available = false;
}

static int hg1_huawei_quiesce(void)
{
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&luna_omci_lock, flags);
	hg1_huawei_cancel_clock_locked();
	ret = hg1_huawei_release_locked();
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	if (ret)
		pr_warn_ratelimited("luna-gpon: switch QoS release failed: %d\n", ret);
	return ret;
}

static void hg1_huawei_nic_reset_begin(void)
{
	unsigned long flags;
	bool active;
	int ret;

	lockdep_assert_held(&bosa_lock);
	spin_lock_irqsave(&luna_omci_lock, flags);
	active = hg1_huawei.qos.active;
	ret = hg1_huawei_release_locked();
	hg1_huawei.restore_qos = !ret && active;
	/* Ethernet recovery must remain available after an optical fault. */
	if (ret && active)
		hg1_huawei_quarantine_locked();
	spin_unlock_irqrestore(&luna_omci_lock, flags);
}

static void hg1_huawei_nic_reset_end(void)
{
	unsigned long flags;
	struct omci_huawei_qos qos;
	int ret;

	lockdep_assert_held(&bosa_lock);
	spin_lock_irqsave(&luna_omci_lock, flags);
	if (!hg1_huawei.restore_qos)
		goto out;

	hg1_huawei.restore_qos = false;
	ret = omci_huawei_active_qos(&hg1_huawei.mib, &qos) ?
	      rtl9602c_uni_qos_apply(&hg1_huawei.qos, &sw_io, HG1_HUAWEI_GE_PORT, &qos) :
	      -EINVAL;
	hg1_huawei.qos_error = ret;
	if (ret)
		hg1_huawei_quarantine_locked();
out:
	spin_unlock_irqrestore(&luna_omci_lock, flags);
}

static int hg1_olt_clock_set(const char *val, const struct kernel_param *kp)
{
	unsigned long flags;
	bool allow;
	int ret;

	ret = kstrtobool(val, &allow);
	if (ret)
		return ret;
	mutex_lock(&bosa_lock);
	spin_lock_irqsave(&luna_omci_lock, flags);
	if (!hg1_huawei.available)
		ret = -ENODEV;
	else if (luna_activation_ready || luna_stopping)
		ret = -EBUSY;
	else {
		hg1_huawei.clock_allowed = allow;
		hg1_huawei_cancel_clock_locked();
	}
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	mutex_unlock(&bosa_lock);
	return ret;
}
static const struct kernel_param_ops hg1_olt_clock_ops = { .set = hg1_olt_clock_set };
module_param_cb(hg1_olt_clock, &hg1_olt_clock_ops, NULL, 0200);
MODULE_PARM_DESC(hg1_olt_clock, "Allow the Huawei OLT to set the clock using UTC");

static void hg1_huawei_health(struct seq_file *s)
{
	bool available, qos_active;
	unsigned long flags;
	unsigned int clock;
	int qos_error, clock_error;

	spin_lock_irqsave(&luna_omci_lock, flags);
	available = hg1_huawei.available;
	qos_active = hg1_huawei.qos.active;
	qos_error = hg1_huawei.qos_error;
	clock = hg1_huawei.clock;
	clock_error = hg1_huawei.clock_error;
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	seq_printf(s, "hg1_huawei_available: %u\nhg1_huawei_qos_active: %u\n"
		   "hg1_huawei_qos_error: %d\nhg1_olt_clock: %u\nhg1_olt_clock_error: %d\n",
		   available, qos_active, qos_error, clock, clock_error);
}

static void hg1_huawei_cancel_work(void)
{
	cancel_work_sync(&hg1_huawei_work);
}

#else
static inline bool hg1_huawei_available(void) { return false; }
static inline bool hg1_huawei_failed(void) { return false; }
static inline void hg1_huawei_attach_locked(struct omci_onu *onu) {}
static inline void hg1_huawei_detach_locked(void) {}
static inline void hg1_huawei_cancel_clock_locked(void) {}
static inline int hg1_huawei_quiesce(void) { return 0; }
static inline void hg1_huawei_nic_reset_begin(void) {}
static inline void hg1_huawei_nic_reset_end(void) {}
static inline void hg1_huawei_health(struct seq_file *s) {}
static inline void hg1_huawei_cancel_work(void) {}
#endif
