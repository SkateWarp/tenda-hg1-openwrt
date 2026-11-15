// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>

static int bosa_lock, gpon_fsm_timer, bosa_cal_error, luna_optical_init_error;
static bool hg1_ram_retry_eligible, hg1_ram_retry_used, luna_stopping;
static bool luna_hg1_rx_staged, luna_hg1_identity_staged, inhibited;
static struct { int error; bool attempted, running; } hg1_opt;
static int read_calls, start_calls, gpio_readback, next_error;

static void lockdep_assert_held(const int *lock) { assert(lock == &bosa_lock && *lock); }
static bool timer_pending(const int *timer) { return *timer; }
static bool hg1_optics_inhibited(void) { return inhibited; }
static int hg1_optics_read_tx_locked(bool disable)
{
	assert(disable && inhibited && !hg1_opt.running);
	read_calls++;
	return gpio_readback;
}
static int hg1_optics_start_locked(void)
{
	assert(hg1_ram_retry_used && !hg1_ram_retry_eligible && !hg1_opt.error);
	assert(luna_hg1_rx_staged && luna_hg1_identity_staged);
	start_calls++;
	hg1_opt.error = bosa_cal_error = luna_optical_init_error = next_error;
	hg1_opt.running = !next_error;
	return next_error;
}
#define pr_info(...) do { if (false) printf(__VA_ARGS__); } while (0)
#include "retry.inc"

static void setup(void)
{
	bosa_lock = 1;
	gpon_fsm_timer = 0;
	luna_stopping = false;
	luna_hg1_rx_staged = luna_hg1_identity_staged = inhibited = true;
	hg1_ram_retry_eligible = true;
	hg1_ram_retry_used = false;
	bosa_cal_error = luna_optical_init_error = hg1_opt.error = -EIO;
	hg1_opt.attempted = true;
	hg1_opt.running = false;
	read_calls = start_calls = next_error = 0;
	gpio_readback = 1;
}

int main(void)
{
	setup();
	assert(hg1_ram_retry_late_locked() == 0);
	assert(hg1_opt.running && !hg1_opt.error && !bosa_cal_error && !luna_optical_init_error);
	assert(read_calls == 1 && start_calls == 1);
	assert(hg1_ram_retry_late_locked() == -EALREADY && start_calls == 1 && read_calls == 1);

	for (int n = 0; n < 3; n++) {
		setup();
		next_error = n == 0 ? -ETIMEDOUT : (n == 1 ? -EIO : -ENOENT);
		assert(hg1_ram_retry_late_locked() == -EIO);
		assert(hg1_opt.error == -EIO && bosa_cal_error == -EIO && luna_optical_init_error == -EIO);
		assert(!hg1_opt.running && hg1_ram_retry_used && start_calls == 1);
		assert(hg1_ram_retry_late_locked() == -EALREADY && start_calls == 1 && read_calls == 1);
	}
	for (int n = 0; n < 11; n++) {
		int expected = -EPERM;

		setup();
		switch (n) {
		case 0: hg1_ram_retry_eligible = false; break;
		case 1: hg1_opt.error = -ETIMEDOUT; break;
		case 2: hg1_opt.attempted = false; break;
		case 3: hg1_opt.running = true; break;
		case 4: inhibited = false; break;
		case 5: luna_stopping = true; break;
		case 6: gpon_fsm_timer = 1; break;
		case 7: luna_hg1_rx_staged = false; expected = -EAGAIN; break;
		case 8: luna_hg1_identity_staged = false; expected = -EAGAIN; break;
		case 9: gpio_readback = 0; expected = -EIO; break;
		case 10: gpio_readback = -ENODEV; expected = -ENODEV; break;
		}
		int original = hg1_opt.error;

		assert(hg1_ram_retry_late_locked() == expected);
		assert(!hg1_ram_retry_used && !start_calls && hg1_opt.error == original);
		assert(read_calls == (n >= 9));
	}
	puts("15 cold retry cases passed");
	return 0;
}
