/* SPDX-License-Identifier: GPL-2.0-only */
/* Exercise the production WAN classifier ownership code with an isolated table port. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
#define L2_CF_MATCH_TYPE 4
#define L2_CF_ACTION_TYPE 5
#define L2_CF_RULE_BASE 256
#define L34_CF_CFG 0x1600c
#define L34_CF_P1_COUNT_SH 5
#define L34_CF_L2_WAN_SH 17
#define L34_CF_ACTION_CTRL 0x16038
#define L34_CF_SID_ENABLE (1u << 5)
#define WAN_FIELD (15u << L34_CF_L2_WAN_SH)

struct rtl9602c_l34 {
	bool cf_owned;
	u8 cf_idx, cf_sid, cf_saved_wan;
	u32 rule[2], mask[2], action[3], cfg, control;
	int fail_at, dropped_at, reads, writes;
	bool timed_out;
};

/* Compiled from the prepared tree's real flowcore translation unit. */
extern void l34_cf_wan_encode(u32 rule[2], u32 mask[2], u32 action[3], u8 netif, u8 sid);

static u32 *bank(struct rtl9602c_l34 *l, u8 type, u16 addr, unsigned int n)
{
	assert(addr == 0 || addr == L2_CF_RULE_BASE);
	if (type == L2_CF_ACTION_TYPE) {
		assert(!addr && n == 3);
		return l->action;
	}
	assert(type == L2_CF_MATCH_TYPE && n == 2);
	return addr ? l->rule : l->mask;
}

static u32 l34_rd(struct rtl9602c_l34 *l, u32 reg)
{
	assert(reg == L34_CF_CFG || reg == L34_CF_ACTION_CTRL);
	return reg == L34_CF_CFG ? l->cfg : l->control;
}

static void l34_wr(struct rtl9602c_l34 *l, u32 reg, u32 value)
{
	assert(reg == L34_CF_CFG || reg == L34_CF_ACTION_CTRL);
	if (reg == L34_CF_CFG)
		l->cfg = value;
	else
		l->control = value;
}

static int l34_cf_read(struct rtl9602c_l34 *l, u8 type, u16 addr, u32 *w, unsigned int n)
{
	l->reads++;
	if (l->timed_out)
		return -ETIMEDOUT;
	memcpy(w, bank(l, type, addr, n), n * sizeof(*w));
	return 0;
}

static int l34_cf_write(struct rtl9602c_l34 *l, u8 type, u16 addr, const u32 *v, unsigned int n)
{
	l->writes++;
	if (l->timed_out)
		return -ETIMEDOUT;
	if (l->writes != l->dropped_at)
		memcpy(bank(l, type, addr, n), v, n * sizeof(*v));
	/* Model a write that reached the switch before the access timed out. */
	if (l->writes == l->fail_at) {
		l->timed_out = true;
		return -ETIMEDOUT;
	}
	return 0;
}

#include "hg1_l34_cf_owner.inc"

static void assert_released(struct rtl9602c_l34 *l, u32 cfg)
{
	const u32 zero[3] = {};
	assert(!l->cf_owned && !l->control && l->cfg == cfg);
	assert(!memcmp(l->action, zero, sizeof(l->action)));
	assert(!memcmp(l->mask, zero, sizeof(l->mask)));
	assert(!memcmp(l->rule, zero, sizeof(l->rule)));
}

int main(void)
{
	struct rtl9602c_l34 l;
	int i;

	for (i = 0; i < 2; i++) {
		u32 before = 0x80000000u | (i ? WAN_FIELD : 0);
		memset(&l, 0, sizeof(l));
		l.cfg = before;
		assert(l34_cf_wan_claim(&l, 0, 1) == 0);
		assert(l34_cf_wan_claim(&l, 0, 1) == 0);
		assert(l34_cf_wan_claim(&l, 0, 7) == -EBUSY);
		assert(l.cf_owned && l.rule[1] && l.action[0] == 0x01800000u);
		l.cfg |= 2;
		assert(l34_cf_wan_release(&l) == 0);
		assert_released(&l, before | 2);
	}
	for (i = 0; i < 5; i++) {
		u32 *foreign;
		memset(&l, 0, sizeof(l));
		foreign = i == 0 ? l.rule : i == 1 ? l.mask : i == 2 ? l.action :
			  i == 3 ? &l.control : &l.cfg;
		*foreign = i == 4 ? (2u << L34_CF_L2_WAN_SH) : 1;
		assert(l34_cf_wan_claim(&l, 0, 1) == -EBUSY);
		assert(*foreign && !l.writes && !l.cf_owned);
	}
	for (i = 1; i <= 6; i++) {
		memset(&l, 0, sizeof(l));
		l.fail_at = i;
		if (i <= 3)
			assert(l34_cf_wan_claim(&l, 0, 1) == -ETIMEDOUT);
		else {
			assert(l34_cf_wan_claim(&l, 0, 1) == 0);
			assert(l34_cf_wan_release(&l) == -ETIMEDOUT);
		}
		assert(l.cf_owned && l34_cf_wan_release(&l) == -ETIMEDOUT);
		l.timed_out = false;
		assert(l34_cf_wan_release(&l) == 0);
		assert_released(&l, 0);
	}
	memset(&l, 0, sizeof(l));
	l.dropped_at = 2;
	assert(l34_cf_wan_claim(&l, 0, 1) == -EIO);
	assert(l.cf_owned && l.writes == 2 && !l.rule[1] && !l.control);
	assert(l34_cf_wan_release(&l) == 0);
	assert_released(&l, 0);
	memset(&l, 0, sizeof(l));
	assert(l34_cf_wan_claim(&l, 0, 1) == 0);
	l.dropped_at = l.writes + 1;
	assert(l34_cf_wan_release(&l) == -EIO);
	assert(l.rule[1] && l.control == L34_CF_SID_ENABLE && l.action[0] == 0x01800000u);
	l.dropped_at = 0;
	l.action[0] = 7;
	assert(l34_cf_wan_release(&l) == -ESTALE);
	assert(l.action[0] == 7 && l.cf_owned && l.writes == 4);
	l.action[0] = 0x01800000u;
	l.cfg = 6u << L34_CF_L2_WAN_SH;
	assert(l34_cf_wan_release(&l) == 0);
	assert_released(&l, 6u << L34_CF_L2_WAN_SH);
	puts("PASS: claim, foreign owner, partial write, restore, retry, drift and readback");
	return 0;
}
