/* SPDX-License-Identifier: GPL-2.0-only
 * Supervisor tests of the exact proposed helper with modeled I/O only. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hg1_gpio_baseline_seq.h"

enum { SNAP = 1, REQUEST, WAIT };
struct event { unsigned kind, stage, bit, set, us; };
struct fault { unsigned kind, stage, after; int code; };
struct model {
	struct hg1_gpio_baseline_state live;
	struct hg1_gpio_baseline_result *result;
	struct event events[40];
	unsigned count, requests, waits, captures[HG1_GPIO_BASELINE_STAGE_COUNT];
	struct fault fault[2];
	unsigned bad_guard_stage, bad_guard;
	unsigned bad_data_stage, bad_data_mask;
	int reject_low;
};
static unsigned cases, assertions;
#define CHECK(x) do { assertions++; if (!(x)) { \
	fprintf(stderr, "case=%u line=%u failed: %s\n", cases, __LINE__, #x); exit(1); \
} } while (0)

static unsigned stage_for(struct model *m, const void *out, int request)
{
	unsigned i;
	for (i = 1; i < HG1_GPIO_BASELINE_STAGE_COUNT; i++) {
		const void *p = request ? (const void *)&m->result->obs[i].req_pre_data :
			(const void *)&m->result->obs[i].state;
		if (p == out) return i;
	}
	CHECK(0);
	return 0;
}
static int inject(struct model *m, unsigned kind, unsigned stage, unsigned after)
{
	unsigned i;
	for (i = 0; i < 2; i++)
		if (m->fault[i].kind == kind && m->fault[i].stage == stage &&
		    m->fault[i].after == after) return m->fault[i].code;
	return 0;
}
static void log_event(struct model *m, struct event e)
{
	CHECK(m->count < 40);
	m->events[m->count++] = e;
	if (e.kind != WAIT) CHECK(++m->captures[e.stage] == 1);
}
static void corrupt_guard(struct model *m)
{
	switch (m->bad_guard) {
	case 0: m->live.mode ^= 1; break;
	case 1: m->live.dir &= ~1u; break;
	case 2: m->live.dir &= ~0x2000u; break;
	case 3: m->live.select &= ~1u; break;
	case 4: m->live.select &= ~0x2000u; break;
	case 5: m->live.uscfg ^= 8; break;
	case 6: m->live.proc |= 1; break;
	case 7: m->live.gate |= 1; break;
	default: CHECK(0);
	}
}
static int snapshot(void *ctx, struct hg1_gpio_baseline_state *out)
{
	struct model *m = ctx;
	unsigned st = stage_for(m, out, 0);
	int rc;
	log_event(m, (struct event){ SNAP, st, 0, 0, 0 });
	if ((rc = inject(m, SNAP, st, 0))) return rc;
	if (m->bad_guard_stage == st) corrupt_guard(m);
	if (m->bad_data_stage == st) m->live.data ^= m->bad_data_mask;
	*out = m->live;
	return inject(m, SNAP, st, 1);
}
static int request(void *ctx, unsigned bit, int set, unsigned *pre, unsigned *post)
{
	struct model *m = ctx;
	unsigned st = stage_for(m, pre, 1);
	int rc;
	CHECK((bit == 0 && (set == 0 || set == 1)) || (bit == 13 && set == 1));
	log_event(m, (struct event){ REQUEST, st, bit, (unsigned)set, 0 });
	m->requests++;
	if ((rc = inject(m, REQUEST, st, 0))) return rc;
	*pre = m->live.data;
	if (bit == 0 && !set && (*pre & 0x2001) != 0x2001) return -EIO;
	if (!(m->reject_low && bit == 0 && !set))
		m->live.data = set ? m->live.data | (1u << bit) : m->live.data & ~(1u << bit);
	*post = m->live.data;
	return inject(m, REQUEST, st, 1);
}
static int delay(void *ctx, unsigned us)
{
	struct model *m = ctx;
	int rc;
	CHECK(us == 10 || us == 90);
	log_event(m, (struct event){ WAIT, us, 0, 0, us });
	m->waits += us;
	if ((rc = inject(m, WAIT, us, 0))) return rc;
	return inject(m, WAIT, us, 1);
}
static void init(struct model *m, struct hg1_gpio_baseline_result *r)
{
	memset(m, 0, sizeof(*m)); memset(r, 0xa5, sizeof(*r));
	m->result = r;
	m->live = (struct hg1_gpio_baseline_state){ 0x01024040, 0x2001,
		0xa5a52001, 0x2001, 8, 0, 2 };
}
static int execute(struct model *m)
{
	const struct hg1_gpio_baseline_ops ops = { m, snapshot, request, delay };
	struct hg1_gpio_baseline_result *r = m->result;
	unsigned i, n = 0;
	int ret = hg1_gpio_baseline_run(&ops, r);
	CHECK(ret == (r->main_status ? r->main_status : r->cleanup_status));
	CHECK(m->waits == r->wait_requested_us && m->waits <= 100);
	for (i = 1; i < HG1_GPIO_BASELINE_STAGE_COUNT; i++) {
		const struct hg1_gpio_baseline_obs *o = &r->obs[i];
		CHECK(o->stage == 0 || (unsigned)o->stage == i);
		if (o->stage) CHECK(o->observed == (o->cb_status == 0));
		else CHECK(!o->observed && !o->cb_status && !o->guard_fail);
	}
	for (i = 0; i < m->count; i++) if (m->events[i].kind == REQUEST) {
		const unsigned bits[] = { 0, 13, 0 }, levels[] = { 0, 1, 1 };
		CHECK(n < 3 && m->events[i].bit == bits[n] && m->events[i].set == levels[n]);
		n++;
	}
	CHECK(n == 0 || n == 3);
	return ret;
}

int main(void)
{
	struct model m;
	struct hg1_gpio_baseline_result r;
	struct event baseline[40];
	unsigned total, i, j, after, before;
	int ret;

	cases++; init(&m, &r); CHECK(execute(&m) == 0);
	CHECK(m.requests == 3 && m.waits == 100 && (m.live.data & 0x2001) == 0x2001);
	total = m.count; memcpy(baseline, m.events, sizeof(baseline));
	/* Every callback fails both before and after its modeled effect. */
	for (i = 0; i < total; i++) for (after = 0; after < 2; after++) {
		cases++; init(&m, &r);
		m.fault[0] = (struct fault){ baseline[i].kind, baseline[i].stage, after, -EREMOTEIO };
		ret = execute(&m); CHECK(ret == -EREMOTEIO);
		before = baseline[i].kind == SNAP && baseline[i].stage <= HG1_GPIO_BASELINE_STAGE_LOW0_PRE;
		CHECK(m.requests == (before ? 0u : 3u));
		if (baseline[i].kind == WAIT || baseline[i].stage < HG1_GPIO_BASELINE_STAGE_CLEAN13_PRE)
			CHECK(r.main_status == -EREMOTEIO);
		else CHECK(!r.main_status && r.cleanup_status == -EREMOTEIO);
	}
	/* Main and cleanup errors are independently preserved under two faults. */
	for (i = 0; i < total; i++) for (j = 0; j < total; j++) {
		if (baseline[i].kind == SNAP && baseline[i].stage <= HG1_GPIO_BASELINE_STAGE_LOW0_PRE) continue;
		if (baseline[i].kind != WAIT && baseline[i].stage >= HG1_GPIO_BASELINE_STAGE_CLEAN13_PRE) continue;
		if (baseline[j].kind == WAIT || baseline[j].stage < HG1_GPIO_BASELINE_STAGE_CLEAN13_PRE) continue;
		cases++; init(&m, &r);
		m.fault[0] = (struct fault){ baseline[i].kind, baseline[i].stage, 0, -EREMOTEIO };
		m.fault[1] = (struct fault){ baseline[j].kind, baseline[j].stage, 0, -ENOSPC };
		CHECK(execute(&m) == -EREMOTEIO);
		CHECK(r.main_status == -EREMOTEIO && r.cleanup_status == -ENOSPC && m.requests == 3);
	}
	/* Each independently read guard can fail at every snapshot boundary. */
	for (i = 0; i < total; i++) if (baseline[i].kind == SNAP) for (j = 0; j < 8; j++) {
		cases++; init(&m, &r); m.bad_guard_stage = baseline[i].stage; m.bad_guard = j;
		CHECK(execute(&m) == -EIO);
		before = baseline[i].stage <= HG1_GPIO_BASELINE_STAGE_LOW0_PRE;
		CHECK(m.requests == (before ? 0u : 3u));
	}
	/* Both-high initial predicate: neither single-high state is sufficient. */
	for (i = 0; i < 3; i++) {
		const unsigned levels[] = { 0, 1, 0x2000 };
		cases++; init(&m, &r); m.live.data = levels[i];
		CHECK(execute(&m) == -EIO && !m.requests && !m.waits);
	}
	cases++; init(&m, &r); m.reject_low = 1;
	CHECK(execute(&m) == -EIO && r.main_status == -EIO && !r.cleanup_status && !m.waits);
	/* A high GPIO0 before restoration is already a valid restoration state. */
	cases++; init(&m, &r); m.bad_data_stage = HG1_GPIO_BASELINE_STAGE_CLEAN13_PRE; m.bad_data_mask = 1;
	CHECK(execute(&m) == 0 && !r.cleanup_status);
	for (i = HG1_GPIO_BASELINE_STAGE_LOW0_POST; i <= HG1_GPIO_BASELINE_STAGE_LOW0_WAIT100; i++) {
		cases++; init(&m, &r); m.bad_data_stage = i; m.bad_data_mask = 1;
		CHECK(execute(&m) == -EIO && r.main_status == -EIO && !r.cleanup_status);
		CHECK(m.waits == (i == HG1_GPIO_BASELINE_STAGE_LOW0_POST ? 0u :
			i == HG1_GPIO_BASELINE_STAGE_LOW0_WAIT10 ? 10u : 100u));
	}
	for (i = 0; i < 2; i++) {
		cases++; init(&m, &r); m.bad_data_stage = HG1_GPIO_BASELINE_STAGE_CLEAN0_POST;
		m.bad_data_mask = i ? 0x2000 : 1;
		CHECK(execute(&m) == -EIO && !r.main_status && r.cleanup_status == -EIO);
	}
	cases++; init(&m, &r); CHECK(hg1_gpio_baseline_run(NULL, &r) == -EINVAL);
	CHECK(r.main_status == -EINVAL && !m.count);
	cases++; CHECK(hg1_gpio_baseline_run(NULL, NULL) == -EINVAL);
	printf("{\"passed\":true,\"cases\":%u,\"assertions\":%u,\"baseline_callbacks\":%u,\"modeled_io_only\":true}\n", cases, assertions, total);
	return 0;
}
