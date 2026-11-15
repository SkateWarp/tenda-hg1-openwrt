/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef uint32_t u32;
typedef unsigned long long u64;
#define NSEC_PER_USEC 1000ull
#define GPON_RST_DONE (1u << 8)
#define GPON_SOFT_RST 1u
#define GPON_ONU_STATE_MASK 7u
enum { GPON_RESET, GPON_GTC_DS_ONU_ID_STATUS, GPON_GTC_US_CFG, GPON_GTC_US_PROC_MODE,
       PI_PONIP_CTL_US, SOC_IO_GPIO_EN, SOC_IO_MODE_EN };

static int bosa_lock, fake_work, pin_power, pin_disable, gpon_fsm_timer;
static int *laser_tx_pwr = &pin_power, *laser_tx_dis = &pin_disable;
static int luna_ds_ploam_work;
static int luna_gpon_irq = 11;
static bool luna_stopping, software_inhibit;
static struct { bool running; } hg1_opt;
static u32 registers[7];
static u64 now;
static bool high_in_control, high_in_treatment, bad_reset, stuck_gates, lost_disable;
static int power_error, wait_error, reads, lows, restores, pulse_count, masked, closes;

static void lockdep_assert_held(int *lock) { assert(lock == &bosa_lock && *lock); }
static u64 ktime_get_ns(void) { return now += 1000; }
static u64 div_u64(u64 a, u64 b) { return a/b; }
static u32 gpon_rd(int reg) { return registers[reg]; }
static u32 pi_rd(int reg) { return registers[reg]; }
static u32 sw_rd(int reg) { return registers[reg]; }
static void gpon_wr(int reg, u32 value)
{
	assert(reg == GPON_RESET && pin_power == 1 && pin_disable == 1);
	assert(masked && !hg1_opt.running && registers[GPON_GTC_US_CFG] == 8);
	if (value == GPON_SOFT_RST) {
		pulse_count++;
		registers[reg] = !bad_reset;
	} else {
		assert(value == 0 && pulse_count == 1);
		registers[reg] = wait_error ? 0 : GPON_RST_DONE;
		registers[GPON_GTC_US_PROC_MODE] = 1;
	}
}
static int gpon_wait_rst_done(void) { return wait_error; }
static bool timer_pending(const int *timer) { return *timer; }
static int gpiod_get_raw_value(const int *pin) { reads++; return *pin; }
static int gpiod_get_direction(const int *pin) { (void)pin; return 0; }
static bool hg1_optics_inhibited(void) { return software_inhibit; }
static int hg1_optics_check_tx_inhibit_locked(bool inhibit)
{
	assert(inhibit);
	return pin_disable != 1 || registers[GPON_GTC_US_PROC_MODE] != 0 ? -EIO : 0;
}
static int hg1_optics_read_tx_locked(bool inhibit)
{
	int rc = hg1_optics_check_tx_inhibit_locked(inhibit);
	return rc ? rc : gpiod_get_raw_value(laser_tx_pwr);
}
static int gpiod_set_raw_value(int *pin, bool high)
{
	assert(pin == laser_tx_pwr);
	if (high) {
		restores++;
		*pin = 1;
		return 0;
	}
	assert(pin_disable == 1 && masked && !registers[GPON_GTC_US_PROC_MODE]);
	lows++;
	*pin = pulse_count ? high_in_treatment : high_in_control;
	return power_error;
}
static void luna_close_upstream(void)
{
	closes++;
	if (!stuck_gates)
		registers[GPON_GTC_US_PROC_MODE] = 0;
}
static int hg1_close_upstream_for_reset(const char *phase)
{
	assert(phase);
	luna_close_upstream();
	return stuck_gates ? -EIO : 0;
}
static int luna_gpio_drive(int *pin, bool high, const char *reason)
{
	assert(high && reason);
	*pin = 1;
	return 0;
}
static void disable_irq(int irq) { assert(irq == luna_gpon_irq); masked++; }
static void enable_irq(int irq) { assert(irq == luna_gpon_irq); masked--; }
static void cancel_work_sync(int *work) { assert(work == &luna_ds_ploam_work); fake_work++; }
static void usleep_range(unsigned int min, unsigned int max)
{
	assert(min == 10000 && max == 11000);
	now += min * NSEC_PER_USEC;
	if (lost_disable)
		pin_disable = 0;
}
#define pr_info(...) do { if (false) printf(__VA_ARGS__); } while (0)
#include "probe.inc"

static void fixture(void)
{
	bosa_lock = pin_disable = pin_power = software_inhibit = 1;
	gpon_fsm_timer = luna_stopping = hg1_opt.running = 0;
	registers[GPON_RESET] = GPON_RST_DONE;
	registers[GPON_GTC_DS_ONU_ID_STATUS] = 1;
	registers[GPON_GTC_US_CFG] = 8;
	registers[GPON_GTC_US_PROC_MODE] = 0;
	high_in_control = high_in_treatment = true;
	bad_reset = stuck_gates = lost_disable = false;
	power_error = wait_error = reads = lows = restores = pulse_count = masked = closes = 0;
	hg1_ram_late_gpio0 = false;
}

int main(void)
{
	int cases = 0;

	fixture();
	hg1_ram_probe_mac_locked();
	assert(lows == 2 && restores == 2 && pulse_count == 1 && closes == 1);
	assert(pin_power && pin_disable && !masked);
	cases++;

	fixture();
	high_in_treatment = false;
	hg1_ram_probe_mac_locked();
	assert(lows == 2 && restores == 2 && pulse_count == 1 && pin_power && !masked);
	cases++;

	fixture();
	high_in_control = false;
	hg1_ram_probe_mac_locked();
	assert(lows == 1 && restores == 1 && pulse_count == 0 && pin_power && !masked);
	cases++;

	fixture();
	wait_error = -ETIMEDOUT;
	hg1_ram_probe_mac_locked();
	assert(lows == 1 && restores == 1 && pulse_count == 1 && closes == 1);
	assert(!registers[GPON_GTC_US_PROC_MODE] && pin_power && pin_disable && !masked);
	cases++;

	fixture();
	bad_reset = true;
	hg1_ram_probe_mac_locked();
	assert(lows == 1 && pulse_count == 1 && closes == 1 && pin_power && pin_disable && !masked);
	cases++;

	fixture();
	stuck_gates = true;
	hg1_ram_probe_mac_locked();
	assert(lows == 1 && pulse_count == 1 && closes == 2 && pin_power && pin_disable && !masked);
	cases++;

	fixture();
	power_error = -EIO;
	hg1_ram_probe_mac_locked();
	assert(lows == 1 && restores == 1 && pulse_count == 0 && pin_power && !masked);
	cases++;

	fixture();
	lost_disable = true;
	hg1_ram_probe_mac_locked();
	assert(lows == 1 && restores == 1 && pulse_count == 0 && pin_power && pin_disable && !masked);
	cases++;

	for (unsigned int scenario = 0; scenario < 7; scenario++) {
		fixture();
		switch (scenario) {
		case 0: pin_disable = 0; break;
		case 1: pin_power = 0; break;
		case 2: gpon_fsm_timer = 1; break;
		case 3: luna_stopping = true; break;
		case 4: hg1_opt.running = true; break;
		case 5: software_inhibit = false; break;
		case 6: registers[GPON_GTC_DS_ONU_ID_STATUS] = 5; break;
		}
		hg1_ram_probe_mac_locked();
		assert(lows == 0 && restores == 0 && pulse_count == 0 && !masked);
		cases++;
	}
	printf("%d probe sequencing cases passed\n", cases);
	return 0;
}
