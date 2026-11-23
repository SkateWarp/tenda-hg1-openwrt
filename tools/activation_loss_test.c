// SPDX-License-Identifier: GPL-2.0-or-later
/* Link the actual PLOAM core; callbacks below record the board operations it requests. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gpon_ploam.h"

#ifdef __mips__
#define CHECK(condition) assert(condition)
#else
#define CHECK(condition) do { \
	if (!(condition)) { fprintf(stderr, "line %d: %s\n", __LINE__, #condition); exit(1); } \
} while (0)
#endif

static struct gpon_ploam onu;
static const u8 serial[8] = "TEST1234";
static const u8 replacement[8] = "TEST5678";
static enum gpon_ostate hw_state;
static unsigned int tx, eqd_writes, deactivations, reason, below, offered;
static u8 hw_id;
static unsigned int cdr_reseats;
static const struct gpon_ploam_cfg cfg = {
#ifndef GPON_PLOAM_TO2_MS
	.los_rerange_ticks = 30, /* The signed r5 negative control uses its shipping default. */
#endif
	.cdr_reseat_on_reactivate = true,
	.o4_ranging_timeout_ticks = 1000,
};
static void state(void *sh, enum gpon_ostate next) { hw_state = next; }
static void set_id(void *sh, u8 id) { hw_id = id; }
static int enqueue(void *sh, u8 queue, const u8 msg[GPON_PLOAM_US_LEN])
{
	CHECK(hw_state != GPON_O6_POPUP && hw_state != GPON_O7_EMERGENCY);
	tx++;
	if (msg[1] == PLM_US_SERIAL_NUMBER) offered++;
	return 0;
}
static void trace(void *sh, enum gpon_ploam_ev event, u32 a, u32 b)
{
	if (event == GPON_PLOAM_EV_DEACT) { deactivations++; reason = b; }
	if (event == GPON_PLOAM_EV_STATE && (b == GPON_O6_POPUP || b == GPON_O7_EMERGENCY))
		CHECK(hw_state == (enum gpon_ostate)b);
}
static void withdraw(void *sh) { below++; }
static void noop(void *sh) {}
static void cdr_reseat(void *sh) { cdr_reseats++; }
static u32 zero(void *sh) { return 0; }
static int ok(void *sh) { return 0; }
static void burst(void *sh, u32 cfg, const u8 *data, u8 size) {}
static void delay(void *sh, u32 multi, u32 intra) { eqd_writes++; }
static int rng(void *sh, u8 *out, unsigned int len) { CHECK(0); return -1; }
static int stage(void *sh, const u8 key[16]) { CHECK(0); return -1; }
static int arm(void *sh, u32 when) { CHECK(0); return -1; }
static int omcc(void *sh, u16 gem) { return 0; }
static int tcont(void *sh, u8 index, u16 alloc) { return 0; }
static void data(void *sh, u16 gem) { CHECK(0); }
static const struct gpon_ploam_ops ops = {
	.set_hw_state = state, .set_hw_onu_id = set_id, .ploam_tx = enqueue, .trace = trace,
	.get_min_delay = zero, .set_eqd = delay, .boh_write = burst, .us_ploam_flush = noop,
	.on_below_o5 = withdraw, .o5_rearm_burst = noop, .analog_relock = noop,
	.o3_feed_reset = noop, .cdr_reseat = cdr_reseat, .rng = rng, .aes_cancel_switch = ok,
	.aes_stage_key = stage, .aes_arm_switch = arm, .install_omcc = omcc,
	.install_tcont = tcont, .install_data_gem = data, .omci_report_oper_up = noop,
};

static void receive(u8 id, u8 type, u8 first, const u8 *eight, u32 now)
{
	u8 m[GPON_PLOAM_DS_LEN] = {id, type, first};
	if (eight) memcpy(m + 3, eight, 8);
	gpon_ploam_ds(&onu, m, sizeof(m), now);
}
static void require_state(enum gpon_ostate expected)
{
#ifdef __mips__
	CHECK(onu.state == expected && hw_state == expected);
#else
	if (onu.state != expected || hw_state != expected) {
		fprintf(stderr, "expected O%d, observed core O%d and hardware callback O%d\n",
			expected, onu.state, hw_state);
		exit(1);
	}
#endif
}
static void standby_loss(void)
{
	hw_state = GPON_O1_INITIAL;
	hw_id = 0xff;
	tx = offered = cdr_reseats = 0;
	CHECK(!gpon_ploam_init(&onu, &ops, &cfg, NULL, serial));
	gpon_ploam_poll_los(&onu, false, true, 0);
	for (u32 now = 10; now < 170; now += 10) {
		gpon_ploam_poll_los(&onu, false, false, now);
		require_state(GPON_O2_STANDBY);
		gpon_ploam_poll_los(&onu, false, true, now + 1);
		require_state(GPON_O1_INITIAL);
		CHECK(cdr_reseats == 0);
		CHECK(hw_id == 0xff && tx == 0);
	}
	gpon_ploam_poll_los(&onu, false, false, 170);
	require_state(GPON_O2_STANDBY);
	receive(0xff, PLM_DS_UPSTREAM_OVERHEAD, 0, NULL, 171);
	require_state(GPON_O3_SERIAL);
	CHECK(offered == 1 && cdr_reseats == 0);
	gpon_ploam_poll_los(&onu, false, true, 172);
	require_state(GPON_O1_INITIAL);
	CHECK(cdr_reseats == 1);
}

static void register_onu(void)
{
	hw_state = GPON_O1_INITIAL;
	tx = eqd_writes = below = deactivations = offered = reason = 0;
	CHECK(!gpon_ploam_init(&onu, &ops, &cfg, NULL, serial));
	gpon_ploam_tick(&onu);
	receive(0xff, PLM_DS_UPSTREAM_OVERHEAD, 0, NULL, 10);
	require_state(GPON_O3_SERIAL);
	CHECK(offered == 1);
	receive(0xff, PLM_DS_ASSIGN_ONU_ID, 7, serial, 15);
	require_state(GPON_O4_RANGING);
	receive(7, PLM_DS_RANGING_TIME, 0, (const u8[8]){0, 0, 1, 2}, 20);
	require_state(GPON_O5_OPERATION);
	receive(7, PLM_DS_CONFIG_PORT, 1, (const u8[8]){0, 0xb0}, 25);
	CHECK(hw_id == 7 && onu.omcc_installed && onu.omcc_gem == 11);
	receive(7, PLM_DS_BER_INTERVAL, 0, (const u8[8]){0, 0, 80}, 26);
	CHECK(onu.rei_interval_ms == 10);
}
static void declare_loss(u32 start, bool los)
{
	gpon_ploam_poll_los(&onu, los, !los, start);
	require_state(GPON_O6_POPUP);
	CHECK(onu.onu_id == 7 && hw_id == 7 && onu.omcc_installed && below == 1);
}
static void directed(void)
{
	register_onu();
	unsigned int previous_tx = tx, previous_eqd = eqd_writes;
	declare_loss(100, false); /* LOF with optical power */
	receive(7, PLM_DS_POPUP, 0, NULL, 101); /* still unsynchronised */
	require_state(GPON_O6_POPUP);
	gpon_ploam_poll_los(&onu, false, false, 104);
	receive(8, PLM_DS_POPUP, 0, NULL, 105);
	receive(7, PLM_DS_SWIFT_POPUP, 0, NULL, 106); /* Annex D requires broadcast */
	receive(7, PLM_DS_REQUEST_PASSWORD, 0, NULL, 107);
	receive(7, PLM_DS_REQUEST_KEY, 0, NULL, 108);
	receive(7, PLM_DS_CONFIG_PORT, 0, NULL, 109);
	gpon_ploam_poll_provision(&onu, 110);
	require_state(GPON_O6_POPUP);
	CHECK(tx == previous_tx && onu.omcc_installed && onu.rei_interval_ms == 10);
	receive(7, PLM_DS_POPUP, 0, NULL, 199);
	require_state(GPON_O5_OPERATION);
	CHECK(onu.onu_id == 7 && onu.omcc_gem == 11 && eqd_writes == previous_eqd);
	receive(0xff, PLM_DS_POPUP, 0, NULL, 201); /* unsolicited duplicate in O5 */
	require_state(GPON_O5_OPERATION);
}
static void broadcast(void)
{
	register_onu();
	declare_loss(200, true);
	gpon_ploam_poll_los(&onu, false, false, 201);
	receive(0xff, PLM_DS_POPUP, 0, NULL, 202);
	require_state(GPON_O4_RANGING);
	CHECK(onu.onu_id == 7 && onu.eqd == onu.pre_eqd && onu.rei_interval_ms == 10);
	receive(0xff, PLM_DS_SWIFT_POPUP, 0, NULL, 203);
	require_state(GPON_O4_RANGING);
	receive(7, PLM_DS_RANGING_TIME, 0, NULL, 204);
	require_state(GPON_O5_OPERATION);
	gpon_ploam_poll_los(&onu, true, true, 205);
	gpon_ploam_poll_los(&onu, false, false, 206);
	receive(0xff, PLM_DS_SWIFT_POPUP, 0, NULL, 207);
	require_state(GPON_O5_OPERATION);
}
static void expiry(bool signal_clears)
{
	u32 start = 0xffffffc0u;
	register_onu();
	declare_loss(start, true);
	gpon_ploam_poll_los(&onu, !signal_clears, false, start + 60);
	gpon_ploam_poll_los(&onu, !signal_clears, false, start + 99);
	require_state(GPON_O6_POPUP);
	/* A delayed timer must not admit a POPUP on its 100 ms boundary. */
	receive(7, PLM_DS_POPUP, 0, NULL, start + 100);
	require_state(GPON_O1_INITIAL);
	CHECK(hw_id == 0xff && !onu.omcc_installed && !onu.rei_interval_ms);
	gpon_ploam_poll_los(&onu, false, false, start + 101);
	receive(0xff, PLM_DS_SWIFT_POPUP, 0, NULL, start + 102);
	require_state(signal_clears ? GPON_O1_INITIAL : GPON_O2_STANDBY);
	receive(0xff, PLM_DS_UPSTREAM_OVERHEAD, 0, NULL, start + 103);
	require_state(GPON_O3_SERIAL);
	CHECK(offered == 2);
}
static void timer_without_messages(void)
{
	register_onu();
	declare_loss(0, true); /* Zero is a valid monotonic epoch. */
	for (u32 now = 1; now <= 99; now++) {
		gpon_ploam_poll_los(&onu, true, true, now);
		require_state(GPON_O6_POPUP);
	}
	gpon_ploam_poll_los(&onu, true, true, 100);
	require_state(GPON_O1_INITIAL);
	receive(0xff, PLM_DS_UPSTREAM_OVERHEAD, 0, NULL, 105);
	require_state(GPON_O1_INITIAL);
	gpon_ploam_poll_los(&onu, false, false, 110);
	require_state(GPON_O2_STANDBY);
}

static void teardown(void)
{
	register_onu();
	declare_loss(300, false);
	gpon_ploam_poll_los(&onu, false, false, 301);
	receive(8, PLM_DS_DEACTIVATE_ONU, 0x42, NULL, 302);
	require_state(GPON_O6_POPUP);
	receive(7, PLM_DS_DEACTIVATE_ONU, 0x42, (const u8[8]){0xa9}, 303);
	require_state(GPON_O2_STANDBY);
	CHECK(reason == 0x42a9 && deactivations == 1 && hw_id == 0xff);
	receive(0xff, PLM_DS_DEACTIVATE_ONU, 0, NULL, 304);
	CHECK(deactivations == 1);
}
static void disable_during_loss(void)
{
	register_onu();
	declare_loss(400, true);
	receive(0xff, PLM_DS_DISABLE_SN, 0xff, serial, 401);
	require_state(GPON_O7_EMERGENCY);
	receive(0xff, PLM_DS_DISABLE_SN, 0x0f, NULL, 402);
	require_state(GPON_O7_EMERGENCY);
	gpon_ploam_poll_los(&onu, false, false, 405);
	receive(0xff, PLM_DS_DISABLE_SN, 0, serial, 406);
	require_state(GPON_O2_STANDBY);
}
static void emergency(bool enable_all)
{
	register_onu();
	receive(0xff, PLM_DS_DISABLE_SN, 0xff, replacement, 301);
	require_state(GPON_O5_OPERATION);
	receive(0xff, PLM_DS_DISABLE_SN, 0xff, serial, 302);
	require_state(GPON_O7_EMERGENCY);
	CHECK(deactivations == 0 && hw_id == 0xff && !onu.omcc_installed);
	unsigned int previous_tx = tx;
	gpon_ploam_set_sn(&onu, replacement);
	gpon_ploam_sn_changed(&onu, 304);
	gpon_ploam_poll_los(&onu, true, true, 305);
	gpon_ploam_poll_los(&onu, false, false, 506);
	receive(0xff, PLM_DS_CONFIG_PORT, 1, NULL, 507);
	receive(0xff, PLM_DS_SWIFT_POPUP, 0, NULL, 508);
	receive(0xff, PLM_DS_DEACTIVATE_ONU, 0, NULL, 509);
	receive(0xff, PLM_DS_DISABLE_SN, 0, replacement, 510);
	gpon_ploam_poll_sn_reoffer(&onu, 511);
	require_state(GPON_O7_EMERGENCY);
	CHECK(tx == previous_tx);
	receive(0xff, PLM_DS_DISABLE_SN, enable_all ? 0x0f : 0, enable_all ? replacement : serial, 512);
	require_state(GPON_O2_STANDBY);
	CHECK(tx == previous_tx);
}
#ifdef TEST_DIS_STORE
/* The storage mock returns distinct transaction numbers across fresh core
 * instances. A successful completion is delivered explicitly by the test. */
static u32 epoch;
static unsigned int writes;
static bool expect_disable, storage_offline;
static u32 store_dis(void *sh, bool disabled, const u8 blocked[8])
{
	CHECK(hw_state == GPON_O7_EMERGENCY && disabled == expect_disable);
	CHECK(!memcmp(blocked, serial, sizeof(serial)));
	writes++;
	return storage_offline ? 0 : ++epoch;
}
static struct gpon_ploam_cfg durable_cfg;
static struct gpon_ploam_ops durable_ops;
static void cold_start(const u8 advertised[8])
{
	durable_cfg.persist_dis = true;
	durable_ops = ops;
	durable_ops.dis_changed = store_dis;
	hw_state = GPON_O1_INITIAL;
	tx = offered = 0;
	CHECK(!gpon_ploam_init(&onu, &durable_ops, &durable_cfg, NULL, advertised));
	require_state(GPON_O7_EMERGENCY);
	CHECK(!tx && !offered);
}
static void persistent_emergency(void)
{
	u8 empty[8] = {0};
	u32 first, superseded, last;
	unsigned int before;

	durable_cfg.persist_dis = true;
	CHECK(!strcmp(gpon_ploam_init(&onu, &ops, &durable_cfg, NULL, serial), "dis_changed"));
	cold_start(serial);
	receive(0xff, PLM_DS_UPSTREAM_OVERHEAD, 0, NULL, 1);
	receive(0xff, PLM_DS_DISABLE_SN, 0x0f, NULL, 2);
	CHECK(!gpon_ploam_dis_restore(&onu, empty, 3));
	CHECK(!writes && !tx && !onu.dis_restored);
	require_state(GPON_O7_EMERGENCY);
	CHECK(gpon_ploam_dis_restore(&onu, NULL, 4));
	require_state(GPON_O1_INITIAL);
	receive(0xff, PLM_DS_UPSTREAM_OVERHEAD, 0, NULL, 5);
	require_state(GPON_O3_SERIAL);
	expect_disable = true;
	receive(0xff, PLM_DS_DISABLE_SN, 0xff, serial, 6);
	first = epoch;
	CHECK(first && writes == 1);
	/* An enable racing the first DIS write cannot replace the transaction.
	 * A repeated deny received before its ACK cancels this deferred enable. */
	receive(0xff, PLM_DS_DISABLE_SN, 0, serial, 6);
	CHECK(writes == 1 && onu.dis_enable_deferred);
	receive(0xff, PLM_DS_DISABLE_SN, 0xff, serial, 7);
	CHECK(writes == 1 && gpon_ploam_dis_committed(&onu, first, 8));
	CHECK(!gpon_ploam_dis_restore(&onu, NULL, 9));
	require_state(GPON_O7_EMERGENCY);

	/* Simulate a power cut: neither the core nor the advertised SN survives
	 * as runtime state. Supply only the record read by the simulated shell. */
	cold_start(replacement);
	CHECK(gpon_ploam_dis_restore(&onu, serial, 11));
	CHECK(!gpon_ploam_dis_restore(&onu, NULL, 12));
	CHECK(!gpon_ploam_dis_committed(&onu, first, 13));
	receive(0xff, PLM_DS_UPSTREAM_OVERHEAD, 0, NULL, 14);
	receive(0xff, PLM_DS_SWIFT_POPUP, 0, NULL, 15);
	receive(0xfe, PLM_DS_DISABLE_SN, 0, serial, 16);
	receive(0xff, PLM_DS_DISABLE_SN, 0, replacement, 17);
	gpon_ploam_poll_los(&onu, true, false, 18);
	receive(0xff, PLM_DS_DISABLE_SN, 0x0f, NULL, 19);
	gpon_ploam_poll_los(&onu, false, false, 20);
	gpon_ploam_set_sn(&onu, empty);
	gpon_ploam_sn_changed(&onu, 21);
	CHECK(!tx && !offered && writes == 1);
	require_state(GPON_O7_EMERGENCY);

	expect_disable = false;
	receive(0xff, PLM_DS_DISABLE_SN, 0, serial, 22);
	superseded = epoch;
	receive(0xff, PLM_DS_DISABLE_SN, 0x0f, NULL, 23);
	CHECK(superseded != first && writes == 2 && !tx);
	require_state(GPON_O7_EMERGENCY);
	expect_disable = true;
	receive(0xff, PLM_DS_DISABLE_SN, 0xff, serial, 24);
	last = epoch;
	CHECK(last != superseded && !gpon_ploam_dis_committed(&onu, superseded, 25));
	CHECK(gpon_ploam_dis_committed(&onu, last, 26));
	require_state(GPON_O7_EMERGENCY);
	expect_disable = false;
	storage_offline = true;
	receive(0xff, PLM_DS_DISABLE_SN, 0x0f, NULL, 27);
	CHECK(!gpon_ploam_dis_committed(&onu, 0, 28));
	before = writes;
	storage_offline = false;
	receive(0xff, PLM_DS_DISABLE_SN, 0x0f, NULL, 29);
	CHECK(writes == before + 1);
	CHECK(gpon_ploam_dis_committed(&onu, epoch, 30));
	require_state(GPON_O2_STANDBY);
	CHECK(!tx && !gpon_ploam_dis_committed(&onu, epoch, 31));

	cold_start(replacement);
	CHECK(gpon_ploam_dis_restore(&onu, serial, 32));
	receive(0xff, PLM_DS_DISABLE_SN, 0, serial, 33);
	gpon_ploam_poll_los(&onu, false, true, 34);
	CHECK(gpon_ploam_dis_committed(&onu, epoch, 35));
	require_state(GPON_O1_INITIAL);
	CHECK(!tx);

	/* A valid enable received during a fresh DIS is published exactly once
	 * when that disable becomes durable. The later clear needs its own ACK. */
	cold_start(serial);
	CHECK(gpon_ploam_dis_restore(&onu, NULL, 36));
	receive(0xff, PLM_DS_UPSTREAM_OVERHEAD, 0, NULL, 37);
	expect_disable = true;
	storage_offline = true;
	receive(0xff, PLM_DS_DISABLE_SN, 0xff, serial, 38);
	CHECK(onu.dis_request == GPON_DIS_STORE && !onu.dis_cookie);
	storage_offline = false;
	receive(0xff, PLM_DS_DISABLE_SN, 0x0f, NULL, 39);
	first = epoch;
	before = writes;
	receive(0xff, PLM_DS_DISABLE_SN, 0, serial, 40);
	CHECK(writes == before && onu.dis_cookie == first);
	expect_disable = false;
	CHECK(gpon_ploam_dis_committed(&onu, first, 41));
	CHECK(writes == before + 1 && onu.dis_cookie == epoch && epoch != first);
	require_state(GPON_O7_EMERGENCY);
	CHECK(!gpon_ploam_dis_committed(&onu, first, 42));
	CHECK(gpon_ploam_dis_committed(&onu, epoch, 43));
	require_state(GPON_O2_STANDBY);
}
#elif defined(TEST_VOLATILE_DIS)
static void persistent_emergency(void)
{
	register_onu();
	receive(0xff, PLM_DS_DISABLE_SN, 0xff, serial, 301);
	require_state(GPON_O7_EMERGENCY);
	hw_state = GPON_O1_INITIAL;
	CHECK(!gpon_ploam_init(&onu, &ops, &cfg, NULL, serial));
	require_state(GPON_O7_EMERGENCY);
}
#endif

int main(void)
{
	standby_loss();
	directed(); broadcast(); expiry(false); expiry(true); timer_without_messages();
	teardown(); disable_during_loss(); emergency(false); emergency(true);
#if defined(TEST_DIS_STORE) || defined(TEST_VOLATILE_DIS)
	persistent_emergency();
	puts("Persistent emergency stop, cold reconstruction and durable release passed.");
#endif
	puts("GPON activation loss, POPUP addressing, TO2 expiry and emergency stop passed.");
	return 0;
}
