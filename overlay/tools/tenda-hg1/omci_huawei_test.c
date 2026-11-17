// SPDX-License-Identifier: GPL-2.0-or-later
#include <assert.h>
#include <string.h>

#include "gpon_omci_core.h"
#include "gpon_omci_huawei.h"
#include "gpon_omci_me.h"

static struct {
	unsigned int calls;
	bool accept;
	struct omci_huawei_update last;
} hardware;

static bool apply_update(void *context, const struct omci_huawei_update *update)
{
	assert(context == &hardware);
	hardware.calls++;
	hardware.last = *update;
	return hardware.accept;
}

static const struct omci_huawei_apply apply = { &hardware, apply_update };

static u8 get(struct omci_huawei *state, u16 cls, u16 inst, u16 mask,
	      u8 *bytes, unsigned int len, u16 expected_mask)
{
	u16 served, known;
	u8 status = omci_huawei_get(state, cls, inst, mask, bytes, len, &served, &known);

	assert(served == expected_mask && (known & expected_mask) == expected_mask);
	return status;
}

static u8 set(struct omci_huawei *state, u16 cls, u16 inst, u16 mask,
	      const u8 *bytes, unsigned int len, u16 unsup, u16 failed)
{
	u16 unsupported_actual, failed_actual;
	u8 status = omci_huawei_set(state, cls, inst, mask, bytes, len, &apply,
				  &unsupported_actual, &failed_actual);

	assert(unsupported_actual == unsup && failed_actual == failed);
	return status;
}

static const u8 tenda_description[OMCI_HUAWEI_PARTS][OMCI_HUAWEI_PART_BYTES] = {
	"EchoLife HG8010H GPON Ter",
	"minal (CLASS B+/PRODUCT I",
	"D:2102311BQP6RG2000008)",
};

static void reset_and_upload(void)
{
	static const u16 classes[] = {350, 370, 373};
	static const u16 instances[] = {0, 0x0101, 0};
	static const u16 all[] = {0xffff, 0xe000, 0xffff};
	static const unsigned int rows[] = {2, 1, 15};
	struct omci_huawei state;
	u8 record[26];
	u16 masks[16];
	unsigned int i, row;

	omci_huawei_reset(&state);
	for (i = 0; i < 3; i++) {
		u16 listed = 0;

		assert(omci_huawei_class(classes[i]));
		assert(omci_huawei_upload_masks(classes[i], masks) == rows[i]);
		for (row = 0; row < rows[i]; row++) {
			assert(masks[row] && !(listed & masks[row]));
			listed |= masks[row];
			assert(get(&state, classes[i], instances[i], masks[row],
				   record, sizeof(record), masks[row]) == OMCI_RC_OK);
		}
		assert(listed == all[i]);
		assert(get(&state, classes[i], instances[i] + 1, 0x8000, record,
			   sizeof(record), 0) == OMCI_RC_UNKNOWN_INST);
	}
	assert(!omci_huawei_class(65427) && !omci_huawei_upload_masks(65427, masks));
	assert(get(&state, 350, 0, 0x8000, record, 25, 0x8000) == OMCI_RC_OK);
	assert(memcmp(record, (u8[]){0, 2, 1, 2}, 4) == 0);
	assert(get(&state, 370, 0x0101, 0xe000, record, 25, 0xe000) == OMCI_RC_OK);
	assert(memcmp(record, (u8[]){2, 1, 0, 0, 0, 0, 0, 0, 0, 0}, 10) == 0);
	for (i = 0; i < OMCI_HUAWEI_PARTS; i++) {
		u16 mask = OMCI_ATTR_BIT(i + 2);

		assert(get(&state, 373, 0, mask, record, 25, mask) == OMCI_RC_OK);
		assert(memcmp(record, tenda_description[i], OMCI_HUAWEI_PART_BYTES) == 0);
	}
	assert(get(&state, 373, 0, 0xc000, record, 25, 0x8000) == OMCI_RC_ATTR_FAILED);
	assert(record[0] == 3);
}

static void write_attributes_atomically(void)
{
	static const u16 mode = OMCI_ATTR_BIT(2);
	static const u16 date = OMCI_ATTR_BIT(8) | OMCI_ATTR_BIT(9);
	static const u16 clock_and_queue = date | OMCI_ATTR_BIT(15);
	static const u8 date_and_map[] = {0x07, 0xec, 2, 29, 17, 44, 0,
					  0, 0, 0, 0xff, 0xff, 0xff};
	struct omci_huawei state, old;
	u8 payload[26] = {2};
	unsigned int i;

	omci_huawei_reset(&state);
	old = state;
	assert(set(&state, 370, 0x0101, 0x9000, payload, 2, 0x1000, 0x8000) == OMCI_RC_ATTR_FAILED);
	assert(set(&state, 370, 0x0101, mode, payload, 3, 0, mode) == OMCI_RC_ATTR_FAILED);
	assert(set(&state, 373, 0, 0xc000, (u8[]){16}, 1, 0, 0xc000) == OMCI_RC_ATTR_FAILED);
	payload[0] = 16;
	assert(set(&state, 373, 0, 0xc000, payload, sizeof(payload), 0, 0xc000) == OMCI_RC_ATTR_FAILED);
	assert(memcmp(&state, &old, sizeof(old)) == 0 && hardware.calls == 0);
	payload[0] = 2;
	memset(payload + 1, 'X', sizeof(payload) - 1);
	assert(set(&state, 373, 0, 0xc000, payload, sizeof(payload), 0, 0) == OMCI_RC_OK);
	assert(memcmp(state.description, payload, sizeof(payload)) == 0 && hardware.calls == 0);

	old = state;
	assert(set(&state, 370, 0x0101, mode, (u8[]){3, 0, 0, 0}, 4, 0, mode) == OMCI_RC_ATTR_FAILED);
	assert(memcmp(&state, &old, sizeof(old)) == 0 && hardware.calls == 1);
	hardware.accept = true;
	assert(set(&state, 370, 0x0101, mode, (u8[]){3, 0, 0, 0}, 4, 0, 0) == OMCI_RC_OK);
	assert(!hardware.last.set_date && hardware.last.set_qos && hardware.last.qos.enabled);
	assert(hardware.last.qos.uni == 0x0101);
	assert(!hardware.last.qos.map_override);
	for (i = 0; i < 8; i++)
		assert(hardware.last.qos.queue[i] == 0 && hardware.last.qos.weight[i] == 1);
	assert(set(&state, 350, 0, date, (u8[]){0x07, 0xea, 2, 29, 17, 44, 0}, 7, 0, date) == OMCI_RC_ATTR_FAILED);
	assert(hardware.calls == 2);

	old = state;
	hardware.accept = false;
	assert(set(&state, 350, 0, clock_and_queue, date_and_map, sizeof(date_and_map),
		   0, clock_and_queue) == OMCI_RC_ATTR_FAILED);
	assert(memcmp(&state, &old, sizeof(old)) == 0 && hardware.calls == 3);
	hardware.accept = true;
	assert(set(&state, 350, 0, clock_and_queue, date_and_map, sizeof(date_and_map),
		   0, 0) == OMCI_RC_OK);
	assert(hardware.last.set_date && hardware.last.set_qos && hardware.calls == 4);
	assert(hardware.last.qos.map_override);
	assert(hardware.last.date.year == 2028 && hardware.last.date.month == 2);
	assert(hardware.last.date.day == 29 && hardware.last.date.hour == 17);
	assert(hardware.last.date.minute == 44);
	for (i = 0; i < 8; i++)
		assert(hardware.last.qos.queue[i] == 7);
	assert(set(&state, 350, 0, clock_and_queue, date_and_map, sizeof(date_and_map), 0, 0) == OMCI_RC_OK);
	assert(hardware.calls == 4);
	assert(set(&state, 370, 0x0101, mode, (u8[]){0, 0, 0, 0}, 4, 0, 0) == OMCI_RC_OK);
	assert(hardware.last.set_qos && !hardware.last.qos.enabled && hardware.calls == 5);
	omci_huawei_reset(&state);
	assert(state.description[0] == 3 && !state.uni_qos[2] && !state.ability[15]);
	assert(memcmp(state.description + 1, tenda_description, sizeof(tenda_description)) == 0);
}

static void send(struct omci_onu *o, u8 *msg, u8 *reply, u8 action, u16 cls, u16 inst)
{
	static u16 tci;

	omci_put_be16(msg, ++tci);
	msg[2] = 0x40 | action;
	msg[3] = 0x0a;
	omci_put_be16(msg + 4, cls);
	omci_put_be16(msg + 6, inst);
	omci_finalize(msg);
	assert(omci_onu_input_ex(o, msg, OMCI_LEN, reply, NULL) == OMCI_LEN);
	assert((reply[2] & 0x1f) == action && omci_mic_ok(reply, OMCI_LEN));
}

static void omci_profile_exchange(void)
{
	static struct omci_onu onu;
	static struct omci_huawei profile;
	u8 sn[] = { 'T', 'E', 'S', 'T', 0, 0, 0, 1 };
	u8 msg[OMCI_LEN] = {}, reply[OMCI_LEN];
	u16 standard, total, huawei_rows[3] = {};
	unsigned int n;

	hardware.calls = 0;
	hardware.accept = true;
	omci_onu_init(&onu, sn, 0);
	assert(omci_id_set_str(&onu.id, OMCI_ID_EQUIPMENT, "Synthetic-Unit-Model"));
	assert(omci_id_set_str(&onu.id, OMCI_ID_FAREND, "huawei"));
	send(&onu, msg, reply, OMCI_MT_MIB_RESET, OMCI_ME_ONU_DATA, 0);
	send(&onu, msg, reply, OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
	standard = (u16)(reply[8] << 8 | reply[9]);
	assert(!omci_mib_has_class(&onu, 350));
	omci_onu_attach_huawei(&onu, &profile, &apply);
	assert(strcmp(omci_farend_name(&onu), "huawei") == 0);
	send(&onu, msg, reply, OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
	total = (u16)(reply[8] << 8 | reply[9]);
	assert(total == standard + 18);
	for (n = 0; n < total; n++) {
		u16 cls;

		omci_put_be16(msg + 8, n);
		send(&onu, msg, reply, OMCI_MT_MIB_UPLOAD_NX, OMCI_ME_ONU_DATA, 0);
		cls = (u16)(reply[8] << 8 | reply[9]);
		if (cls == 350)
			huawei_rows[0]++;
		else if (cls == 370)
			huawei_rows[1]++;
		else if (cls == 373)
			huawei_rows[2]++;
	}
	assert(huawei_rows[0] == 2 && huawei_rows[1] == 1 && huawei_rows[2] == 15);
	omci_put_be16(msg + 8, OMCI_ATTR_BIT(2));
	send(&onu, msg, reply, OMCI_MT_GET, 373, 1);
	assert(reply[8] == OMCI_RC_UNKNOWN_INST);
	send(&onu, msg, reply, OMCI_MT_GET, 373, 0);
	assert(reply[8] == OMCI_RC_OK && reply[9] == 0x40 && reply[10] == 0);
	assert(memcmp(reply + 11, tenda_description[0], OMCI_HUAWEI_PART_BYTES) == 0);
	send(&onu, msg, reply, OMCI_MT_CREATE, 373, 0);
	assert(reply[8] == OMCI_RC_NOT_SUPPORTED && onu.mds == 0);
	send(&onu, msg, reply, OMCI_MT_GET_NEXT, 350, 0);
	assert(reply[8] == OMCI_RC_NOT_SUPPORTED);
	msg[10] = 3;
	send(&onu, msg, reply, OMCI_MT_SET, 370, 0x0101);
	assert(reply[8] == OMCI_RC_OK && onu.mds == 1 && hardware.calls == 1);
	assert(omci_onu_input_ex(&onu, msg, OMCI_LEN, reply, NULL) == OMCI_LEN);
	assert(reply[8] == OMCI_RC_OK && onu.mds == 1 && hardware.calls == 1);
	hardware.accept = false;
	omci_put_be16(msg + 8, OMCI_ATTR_BIT(8));
	msg[10] = 25;
	send(&onu, msg, reply, OMCI_MT_SET, OMCI_ME_PRIORITY_QUEUE, 0);
	assert(reply[8] == OMCI_RC_ATTR_FAILED && onu.mds == 1 && hardware.calls == 2);
	send(&onu, msg, reply, OMCI_MT_GET, OMCI_ME_PRIORITY_QUEUE, 0);
	assert(reply[8] == OMCI_RC_OK && reply[11] == 1);
	hardware.accept = true;
	send(&onu, msg, reply, OMCI_MT_SET, OMCI_ME_PRIORITY_QUEUE, 0);
	assert(reply[8] == OMCI_RC_OK && onu.mds == 2 && hardware.calls == 3);
	assert(hardware.last.qos.enabled && hardware.last.qos.weight[7] == 5);
	send(&onu, msg, reply, OMCI_MT_GET, OMCI_ME_PRIORITY_QUEUE, 0);
	assert(reply[8] == OMCI_RC_OK && reply[11] == 25);
	hardware.accept = false;
	omci_put_be16(msg + 8, OMCI_ATTR_BIT(2));
	msg[10] = 0;
	send(&onu, msg, reply, OMCI_MT_SET, 370, 0x0101);
	assert(reply[8] == OMCI_RC_ATTR_FAILED && reply[11] == 0x40 && onu.mds == 2);
	send(&onu, msg, reply, OMCI_MT_GET, 370, 0x0101);
	assert(reply[8] == OMCI_RC_OK && reply[11] == 3);
	omci_put_be16(msg + 8, OMCI_ATTR_BIT(1));
	msg[10] = 1;
	send(&onu, msg, reply, OMCI_MT_SET, 373, 0);
	assert(reply[8] == OMCI_RC_OK && onu.mds == 3);
	send(&onu, msg, reply, OMCI_MT_GET, 373, 0);
	assert(reply[8] == OMCI_RC_OK && reply[11] == 1);
	send(&onu, msg, reply, OMCI_MT_MIB_RESET, OMCI_ME_ONU_DATA, 0);
	assert(reply[8] == OMCI_RC_PROCESSING_ERROR && onu.mds == 3 && hardware.calls == 5);
	hardware.accept = true;
	send(&onu, msg, reply, OMCI_MT_MIB_RESET, OMCI_ME_ONU_DATA, 0);
	assert(reply[8] == OMCI_RC_OK && onu.mds == 0 && hardware.calls == 6);
	assert(hardware.last.set_qos && !hardware.last.qos.enabled);
	omci_put_be16(msg + 8, OMCI_ATTR_BIT(2));
	send(&onu, msg, reply, OMCI_MT_GET, 370, 0x0101);
	assert(reply[8] == OMCI_RC_OK && reply[11] == 0);
	omci_put_be16(msg + 8, OMCI_ATTR_BIT(1));
	send(&onu, msg, reply, OMCI_MT_GET, 373, 0);
	assert(reply[8] == OMCI_RC_OK && reply[11] == 3);
	send(&onu, msg, reply, OMCI_MT_GET, OMCI_ME_ONU2_G, 0);
	assert(reply[8] == OMCI_RC_OK && memcmp(reply + 11, "Synthetic-Unit-Model", 20) == 0);
	omci_put_be16(msg + 8, OMCI_ATTR_BIT(2));
	send(&onu, msg, reply, OMCI_MT_GET, 373, 0);
	assert(reply[8] == OMCI_RC_OK);
	assert(memcmp(reply + 11, tenda_description[0], OMCI_HUAWEI_PART_BYTES) == 0);
	omci_onu_reinit(&onu, sn, 0);
	send(&onu, msg, reply, OMCI_MT_MIB_UPLOAD, OMCI_ME_ONU_DATA, 0);
	assert((reply[8] << 8 | reply[9]) == total);
}

int main(void)
{
	reset_and_upload();
	write_attributes_atomically();
	omci_profile_exchange();
	return 0;
}
