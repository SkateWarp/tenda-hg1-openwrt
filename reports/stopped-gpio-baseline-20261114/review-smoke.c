/* Supervisor regression cases. No device or kernel code is executed. */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include "hg1_gpio_baseline_seq.h"

struct model {
	struct hg1_gpio_baseline_state s;
	unsigned snapshots, writes, waits;
	int fail_second_snapshot, ignore_low;
};

static int snapshot(void *ctx, struct hg1_gpio_baseline_state *out)
{
	struct model *m = ctx;
	m->snapshots++;
	if (m->fail_second_snapshot && m->snapshots == 2)
		return -EAGAIN;
	*out = m->s;
	return 0;
}

static int request(void *ctx, unsigned bit, int set, unsigned *pre, unsigned *post)
{
	struct model *m = ctx;
	if (!((bit == 0 && (set == 0 || set == 1)) || (bit == 13 && set == 1)))
		return -EINVAL;
	m->writes++;
	*pre = m->s.data;
	if (!(m->ignore_low && bit == 0 && !set))
		m->s.data = set ? m->s.data | (1u << bit) : m->s.data & ~(1u << bit);
	*post = m->s.data;
	return 0;
}

static int delay(void *ctx, unsigned us)
{
	struct model *m = ctx;
	m->waits += us;
	return 0;
}

int main(void)
{
	unsigned test, failures = 0;
	for (test = 0; test < 3; test++) {
		struct model m = { .s = { .mode = 0x01024040, .dir = 0x2001,
			.data = 0x2001, .select = 0x2001, .uscfg = 8 } };
		struct hg1_gpio_baseline_result r;
		const struct hg1_gpio_baseline_ops ops = { &m, snapshot, request, delay };
		int ret, pass;
		m.ignore_low = test == 1;
		m.fail_second_snapshot = test == 2;
		memset(&r, 0xa5, sizeof(r));
		ret = hg1_gpio_baseline_run(&ops, &r);
		if (test == 0)
			pass = ret == 0 && r.main_status == 0 && r.cleanup_status == 0 &&
				m.writes == 3 && m.waits == 100 && m.s.data == 0x2001;
		else if (test == 1)
			pass = ret == -EIO && r.main_status == -EIO && r.cleanup_status == 0 &&
				m.writes == 3 && m.waits == 0 && m.s.data == 0x2001;
		else
			pass = ret == -EAGAIN && r.main_status == -EAGAIN &&
				m.writes == 0 && m.waits == 0;
		printf("{\"case\":%u,\"passed\":%s,\"return\":%d,\"main\":%d,\"cleanup\":%d,\"writes\":%u,\"requested_wait_us\":%u}\n",
			test, pass ? "true" : "false", ret, r.main_status, r.cleanup_status, m.writes, m.waits);
		failures += !pass;
	}
	return failures ? 1 : 0;
}
