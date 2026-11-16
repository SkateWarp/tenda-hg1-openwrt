/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <linux/errno.h>
#include <stdio.h>
#include <string.h>

#include "gpon_omci_core.h"
#include "gpon_omci_huawei.h"
#include "gpon_omci_me.h"
#include "hwio.h"
#include "rtl9602c_uni_qos.h"

#define QMAP_0 0x1c0b0
#define QMAP_1 0x1c0b4
#define PORT_GROUPS 0x1c0c0
#define WEIGHT0 0x2d824
#define WEIGHT1_3 0x2d838
#define WEIGHT4_6 0x2d83c
#define WEIGHT7 0x2d840
#define QUEUE_TYPES 0x2d860
#define WORDS (0x2d870 / 4)

struct switch_model {
	u32 registers[WORDS];
	unsigned int writes, fail_after;
	bool break_restore;
};

static struct switch_model model;
static u32 before[WORDS];
static struct rtl9602c_uni_qos owner;
static const struct omci_huawei_qos request = {
	.uni = 0x0101,
	.enabled = true,
	.map_override = true,
	.queue = { 7, 6, 5, 4, 3, 2, 1, 0 },
	.weight = { 51, 25, 5, 4, 4, 20, 1, 0 },
};

static u32 read_reg(void *context, u32 offset)
{
	struct switch_model *sw = context;

	assert(offset % 4 == 0 && offset / 4 < WORDS);
	return sw->registers[offset / 4];
}

static void write_reg(void *context, u32 offset, u32 word)
{
	struct switch_model *sw = context;

	assert(offset % 4 == 0 && offset / 4 < WORDS);
	assert(offset == QMAP_1 || offset == PORT_GROUPS || offset == WEIGHT0 ||
	       offset == WEIGHT1_3 || offset == WEIGHT4_6 || offset == WEIGHT7 ||
	       offset == QUEUE_TYPES);
	sw->writes++;
	if (sw->fail_after && sw->writes == sw->fail_after) {
		if (sw->break_restore)
			sw->registers[offset / 4] = 0;
		return;
	}
	if (sw->break_restore && sw->writes > sw->fail_after)
		return;
	sw->registers[offset / 4] = word;
}

static const struct hwio sw_io = { .rd = read_reg, .wr = write_reg, .ctx = &model };

/* Only the MMIO, workqueue and wall clock are simulated. The board adapter
 * below attaches the same model and consumes the same frames as the driver.
 */
static bool luna_hg1, luna_hg1_optics_ready, luna_activation_ready, luna_stopping;
static bool luna_data_admitted;
static unsigned int bosa_lock, luna_omci_lock;
static const void *swcore_base;
static struct { struct omci_onu *onu; } luna_omci;
static unsigned int set_clock_calls;
static int stop_reason;

struct kernel_param { int unused; };
struct kernel_param_ops { int (*set)(const char *, const struct kernel_param *); };
struct seq_file { int unused; };
struct timespec64 { long long tv_sec; long tv_nsec; };
struct work_struct { void (*run)(struct work_struct *); bool pending, disabled; };

#define lockdep_assert_held(lock) assert(*(lock))
#define READ_ONCE(value) (value)
#define WRITE_ONCE(field, value) ((field) = (value))
#define mutex_lock(lock) do { assert(!*(lock)); *(lock) = 1; } while (0)
#define mutex_unlock(lock) do { assert(*(lock)); *(lock) = 0; } while (0)
#define spin_lock_irqsave(lock, flags) do { mutex_lock(lock); (flags) = 0; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); mutex_unlock(lock); } while (0)
#define DECLARE_WORK(name, fn) struct work_struct name = { .run = fn }
#define module_param_cb(name, ops, arg, mode) \
	static const struct kernel_param_ops *const test_param_##name __attribute__((unused)) = ops
#define MODULE_PARM_DESC(...)
#define pr_err(...) ((void)0)
#define pr_warn_ratelimited(...) ((void)0)

static void seq_printf(struct seq_file *s, const char *format, ...) {}

static void schedule_work(struct work_struct *work)
{
	if (!work->disabled)
		work->pending = true;
}

static void cancel_work_sync(struct work_struct *work)
{
	work->pending = false;
}

static bool disable_work_sync(struct work_struct *work)
{
	bool pending = work->pending;

	work->disabled = true;
	cancel_work_sync(work);
	return pending;
}

static void dispatch_work(struct work_struct *work)
{
	assert(work->pending);
	work->pending = false;
	work->run(work);
}

static long long mktime64(unsigned int year, unsigned int month, unsigned int day,
			  unsigned int hour, unsigned int minute, unsigned int second)
{
	assert(year == 2026 && month == 11 && day == 15 && hour == 12);
	assert((minute == 34 || minute == 35) && second == 0);
	return 1794746040LL + 60 * (minute - 34);
}

static bool timespec64_valid_settod(const struct timespec64 *time)
{
	return time->tv_sec > 0 && time->tv_nsec == 0;
}

static bool timespec64_equal(const struct timespec64 *left, const struct timespec64 *right)
{
	return left->tv_sec == right->tv_sec && left->tv_nsec == right->tv_nsec;
}

static long long ktime_get_seconds(void)
{
	return 123;
}

static int do_settimeofday64(const struct timespec64 *time)
{
	assert(bosa_lock && !luna_omci_lock && time->tv_sec == 1794746040LL);
	set_clock_calls++;
	return 0;
}

static int kstrtobool(const char *value, bool *out)
{
	if (value[0] != '0' && value[0] != '1')
		return -EINVAL;
	*out = value[0] == '1';
	return 0;
}

static int hg1_optics_stop_locked(int reason)
{
	assert(bosa_lock && !luna_omci_lock);
	stop_reason = reason;
	luna_hg1_optics_ready = luna_activation_ready = false;
	return 0;
}

#include "luna_hg1_huawei.inc"

static void reset(u32 groups)
{
	memset(&model, 0, sizeof(model));
	model.registers[QMAP_0 / 4] = 0x55fac688;
	model.registers[QMAP_1 / 4] = 0xfaffff00;
	model.registers[PORT_GROUPS / 4] = 0x43210000 | groups;
	model.registers[WEIGHT0 / 4] = 0x0002a987;
	model.registers[WEIGHT1_3 / 4] = 0x80010000;
	model.registers[WEIGHT4_6 / 4] = 0xc0010020;
	model.registers[WEIGHT7 / 4] = 0xa5610100;
	model.registers[QUEUE_TYPES / 4] = 0x13578000;
	memcpy(before, model.registers, sizeof(before));
	memset(&owner, 0, sizeof(owner));
}

static u8 send(struct omci_onu *onu, u8 action, u16 cls, u16 inst,
	       u16 attributes, const u8 *payload, unsigned int length)
{
	static u16 tid;
	struct omci_accepted accepted;
	u8 msg[OMCI_LEN] = {}, reply[OMCI_LEN];

	omci_put_be16(msg, ++tid);
	msg[2] = 0x40 | action;
	msg[3] = 0x0a;
	omci_put_be16(msg + 4, cls);
	omci_put_be16(msg + 6, inst);
	omci_put_be16(msg + 8, attributes);
	if (length)
		memcpy(msg + 10, payload, length);
	omci_finalize(msg);
	mutex_lock(&luna_omci_lock);
	assert(omci_onu_input_ex(onu, msg, OMCI_LEN, reply, &accepted) == OMCI_LEN);
	if (accepted.kind == OMCI_ACCEPT_RESET)
		hg1_huawei_cancel_clock_locked();
	mutex_unlock(&luna_omci_lock);
	assert((reply[2] & 0x1f) == action && omci_mic_ok(reply, OMCI_LEN));
	return reply[8];
}

static u8 enable_queues(struct omci_onu *onu)
{
	const u8 enabled[] = { 3, 0, 0, 0 };

	return send(onu, OMCI_MT_SET, OMCI_ME_HUAWEI_UNI_QOS, 0x0101,
		    OMCI_ATTR_BIT(2), enabled, sizeof(enabled));
}

static u8 send_clock(struct omci_onu *onu, u8 minute)
{
	const u8 value[] = { 0x07, 0xea, 11, 15, 12, minute, 0 };

	return send(onu, OMCI_MT_SET, OMCI_ME_HUAWEI_ABILITY, 0,
		    OMCI_ATTR_BIT(8) | OMCI_ATTR_BIT(9), value, sizeof(value));
}

static void check_omci_updates(void)
{
	static const u8 sn[] = { 'T', 'E', 'S', 'T', 0, 0, 0, 1 };
	static struct omci_onu onu;
	const u8 weight = 25;

	reset(0xe0);
	luna_hg1 = true;
	swcore_base = &model;
	omci_onu_init(&onu, sn, 0);
	assert(hg1_olt_clock_set("1", NULL) == -ENODEV);
	mutex_lock(&luna_omci_lock);
	hg1_huawei_attach_locked(&onu);
	mutex_unlock(&luna_omci_lock);
	luna_omci.onu = &onu;
	assert(hg1_huawei.available && !omci_mib_has_class(&onu, 350));
	assert(omci_id_set_str(&onu.id, OMCI_ID_FAREND, "huawei"));
	omci_onu_reinit(&onu, sn, 0);
	assert(omci_mib_has_class(&onu, 350) && omci_mib_has_class(&onu, 370) &&
	       omci_mib_has_class(&onu, 373));
	assert(model.writes == 0 && strcmp(omci_farend_name(&onu), "huawei") == 0);

	luna_activation_ready = true;
	model.fail_after = 2;
	assert(enable_queues(&onu) == OMCI_RC_ATTR_FAILED && onu.mds == 0);
	assert(!hg1_huawei.qos.active && !hg1_huawei_work.pending);
	assert(memcmp(before, model.registers, sizeof(before)) == 0);
	model.fail_after = 0;
	assert(enable_queues(&onu) == OMCI_RC_OK && onu.mds == 1);
	assert(hg1_huawei.qos.active && model.registers[QUEUE_TYPES / 4] == 0x135780ff);
	assert(send(&onu, OMCI_MT_SET, OMCI_ME_PRIORITY_QUEUE, 7, OMCI_ATTR_BIT(8),
		    &weight, 1) == OMCI_RC_OK && onu.mds == 2);
	assert(model.registers[WEIGHT0 / 4] == 0x0005a987 && hg1_huawei.mib.ds_weights[0] == 25);
	mutex_lock(&bosa_lock);
	hg1_huawei_nic_reset_begin();
	assert(!hg1_huawei.qos.active && memcmp(before, model.registers, sizeof(before)) == 0);
	/* A NIC reset can change the underlying queue defaults. */
	model.registers[WEIGHT0 / 4] = 0x0010a987;
	before[WEIGHT0 / 4] = 0x0010a987;
	hg1_huawei_nic_reset_end();
	mutex_unlock(&bosa_lock);
	assert(hg1_huawei.qos.active && model.registers[WEIGHT0 / 4] == 0x0005a987);

	assert(hg1_olt_clock_set("1", NULL) == -EBUSY);
	assert(send_clock(&onu, 34) == OMCI_RC_OK && !hg1_huawei_work.pending);
	assert(hg1_huawei.clock == HG1_CLOCK_DISABLED && !set_clock_calls);
	assert(send(&onu, OMCI_MT_MIB_RESET, OMCI_ME_ONU_DATA, 0, 0, NULL, 0) == OMCI_RC_OK);
	assert(onu.mds == 0 && !hg1_huawei.qos.active);
	assert(memcmp(before, model.registers, sizeof(before)) == 0);

	luna_activation_ready = false;
	assert(hg1_olt_clock_set("1", NULL) == 0 && hg1_huawei.clock == HG1_CLOCK_WAITING);
	luna_activation_ready = true;
	assert(enable_queues(&onu) == OMCI_RC_OK);
	assert(send_clock(&onu, 34) == OMCI_RC_OK && hg1_huawei.clock == HG1_CLOCK_PENDING);
	assert(!set_clock_calls);
	dispatch_work(&hg1_huawei_work);
	assert(set_clock_calls == 1 && hg1_huawei.clock == HG1_CLOCK_UPDATED);
	assert(send_clock(&onu, 35) == OMCI_RC_OK && hg1_huawei_work.pending);

	/* Explicit stop and the next identity stage can keep the same serial. */
	luna_activation_ready = false;
	assert(hg1_huawei_quiesce() == 0 && !hg1_huawei.qos.active);
	dispatch_work(&hg1_huawei_work);
	assert(set_clock_calls == 1 && hg1_huawei.clock == HG1_CLOCK_WAITING);
	assert(memcmp(before, model.registers, sizeof(before)) == 0);
	assert(omci_id_set_str(&onu.id, OMCI_ID_FAREND, "generic"));
	omci_onu_reinit(&onu, sn, 0);
	assert(!omci_mib_has_class(&onu, 370));

	assert(omci_id_set_str(&onu.id, OMCI_ID_FAREND, "huawei"));
	omci_onu_reinit(&onu, sn, 0);
	model.fail_after = model.writes + 2;
	model.break_restore = true;
	luna_hg1_optics_ready = luna_activation_ready = luna_data_admitted = true;
	assert(enable_queues(&onu) == OMCI_RC_ATTR_FAILED && onu.mds == 0);
	assert(hg1_huawei_failed() && !luna_data_admitted && hg1_huawei_work.pending);
	dispatch_work(&hg1_huawei_work);
	assert(!luna_activation_ready && stop_reason == -EUCLEAN);
	assert(hg1_huawei_quiesce() == -EUCLEAN);
	mutex_lock(&luna_omci_lock);
	hg1_huawei_detach_locked();
	mutex_unlock(&luna_omci_lock);
	assert(!hg1_huawei.available && hg1_huawei_failed());

	/* Shutdown drains pending work and rejects later scheduling. */
	schedule_work(&hg1_huawei_work);
	assert(hg1_huawei_work.pending);
	hg1_huawei_shutdown();
	assert(hg1_huawei_work.disabled && !hg1_huawei_work.pending);
	schedule_work(&hg1_huawei_work);
	assert(!hg1_huawei_work.pending);
}

int main(void)
{
	struct omci_huawei_qos neutral = request;
	struct omci_huawei_qos disable = { .uni = 0x0101 };
	unsigned int writes, i;

	neutral.map_override = false;
	reset(0xe0);
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &disable) == 0 && model.writes == 0);
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &request) == 0);
	writes = model.writes;
	assert(owner.active && owner.override_group == 1);
	assert(model.registers[QMAP_0 / 4] == before[QMAP_0 / 4]);
	assert(model.registers[QMAP_1 / 4] == 0xfa053977);
	assert(model.registers[PORT_GROUPS / 4] == 0x432100e4);
	assert(model.registers[WEIGHT0 / 4] == 0x0033a987);
	assert(model.registers[WEIGHT1_3 / 4] == (0x80000000 | 25 | 5 << 10 | 4 << 20));
	assert(model.registers[WEIGHT4_6 / 4] == (0xc0000000 | 4 | 20 << 10 | 1 << 20));
	assert(model.registers[WEIGHT7 / 4] == before[WEIGHT7 / 4]);
	assert(model.registers[QUEUE_TYPES / 4] == 0x1357807f);
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &request) == 0 && model.writes == writes);
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &neutral) == 0 && owner.active);
	assert(model.registers[QMAP_1 / 4] == before[QMAP_1 / 4]);
	assert(model.registers[PORT_GROUPS / 4] == before[PORT_GROUPS / 4]);
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &disable) == 0 && !owner.active);
	assert(memcmp(before, model.registers, sizeof(before)) == 0);

	/* A group already exclusive to port 1 can be changed in place. */
	reset(0xe4);
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &request) == 0);
	assert(owner.original_group == 1 && owner.override_group == 1);
	assert(model.registers[PORT_GROUPS / 4] == before[PORT_GROUPS / 4]);
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &disable) == 0);
	assert(memcmp(before, model.registers, sizeof(before)) == 0);

	for (i = 1; i <= writes; i++) {
		reset(0xe0);
		model.fail_after = i;
		assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &request) == -EIO);
		assert(!owner.active && !owner.rollback_failed);
		assert(memcmp(before, model.registers, sizeof(before)) == 0);
	}

	reset(0xe0);
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 2, &request) == -EINVAL);
	assert(model.writes == 0);
	model.fail_after = 2;
	model.break_restore = true;
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &request) == -EUCLEAN);
	assert(owner.rollback_failed && !owner.active);
	assert(rtl9602c_uni_qos_apply(&owner, &sw_io, 1, &disable) == -EUCLEAN);
	check_omci_updates();
	puts("HG1 Huawei driver adapter and UNI QoS transactions passed");
	return 0;
}
