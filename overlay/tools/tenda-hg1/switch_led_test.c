// SPDX-License-Identifier: GPL-2.0-or-later
/* Compile the actual switch LED callbacks against a bounded switch model. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __mips__
/* This fixture links without libc; the real kernel provides strchr. */
char *strchr(const char *s, int ch)
{
	for (;; s++) {
		if (*s == (char)ch)
			return (char *)s;
		if (!*s)
			return NULL;
	}
}
#endif

typedef uint32_t u32;
#define CONFIG_LEDS_TRIGGERS 1
#define __init
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define BIT(n) (1u << (n))
#define ABLTY_LINK BIT(4)
#define LED_FORCE_OFF 0
#define LED_FORCE_ON 1
#define LED_REJECT_NAME_CONFLICT BIT(24)
#define LED_DATA_CFG(idx) (0x10 + (idx))
#define container_of(ptr, type, field) ((type *)((char *)(ptr) - offsetof(type, field)))
#define pr_warn(...) ((void)0)

enum led_brightness { LED_OFF = 0, LED_FULL = 255 };
struct led_hw_trigger_type { int unused; };
struct led_classdev {
	const char *name, *default_trigger;
	struct led_hw_trigger_type *trigger_type;
	unsigned int max_brightness, flags;
	void (*brightness_set)(struct led_classdev *, enum led_brightness);
	enum led_brightness (*brightness_get)(struct led_classdev *);
};
struct led_trigger {
	const char *name;
	struct led_hw_trigger_type *trigger_type;
	int (*activate)(struct led_classdev *);
	void (*deactivate)(struct led_classdev *);
};
struct device_node {
	bool ports_present;
	int ports_count, names_count;
	u32 ports[4];
	const char *names[4];
};

static struct led_trigger *active_trigger;
static int trigger_error, classdev_error;
static unsigned int registered, unregistered;
static int led_nports = 1;
static u32 led_ports[8] = { 1, 2 };
static u32 led_pon_idx = 6, led_los_idx = 15;
static unsigned int gpon_led_force_lock;
static u32 registers[512];
static unsigned int writes;

static const struct test_led_map {
	u32 cpu_force_bit;
	u32 link_act;
} leds = { .cpu_force_bit = 15, .link_act = 0x3f };
static const struct test_sw_map { u32 p_ablty, n_copper; } ports = { 0x198, 2 };
static const struct { const struct test_led_map *led; const struct test_sw_map *sw; } map = {
	.led = &leds, .sw = &ports,
}, *swc = &map;

#define spin_lock_irqsave(lock, flags) do { assert(!*(lock)); *(lock) = 1; (flags) = 0; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); assert(*(lock)); *(lock) = 0; } while (0)

static const void *of_find_property(const struct device_node *node, const char *name, int *length)
{
	assert(!strcmp(name, "realtek,port-led-ports") && !length);
	return node->ports_present ? node : NULL;
}

static int of_property_count_u32_elems(const struct device_node *node, const char *name)
{
	assert(!strcmp(name, "realtek,port-led-ports"));
	return node->ports_count;
}

static int of_property_read_u32_array(const struct device_node *node, const char *name, u32 *out, int n)
{
	assert(!strcmp(name, "realtek,port-led-ports") && n == node->ports_count);
	memcpy(out, node->ports, n * sizeof(*out));
	return 0;
}

static int of_property_count_strings(const struct device_node *node, const char *name)
{
	assert(!strcmp(name, "realtek,port-led-names"));
	return node->names_count;
}

static int of_property_read_string_array(const struct device_node *node, const char *name,
					 const char **out, size_t n)
{
	assert(!strcmp(name, "realtek,port-led-names") && n == (size_t)node->names_count);
	memcpy(out, node->names, n * sizeof(*out));
	return n;
}

static bool gpon_led_valid(unsigned int index) { return index < 16; }
static u32 gpon_led_force_reg(unsigned int index) { return index / 16; }

static u32 sw_rd(u32 offset)
{
	assert(offset < ARRAY_SIZE(registers) && gpon_led_force_lock);
	return registers[offset];
}

static u32 gpon_led_force_get(unsigned int index)
{
	return sw_rd(gpon_led_force_reg(index)) >> (index % 16 * 2) & 3;
}

static void sw_field(u32 offset, unsigned int msb, unsigned int lsb, u32 value)
{
	u32 mask = (BIT(msb - lsb + 1) - 1) << lsb;

	assert(!(value << lsb & ~mask));
	registers[offset] = (sw_rd(offset) & ~mask) | (value << lsb);
	writes++;
}

static void gpon_led_port(unsigned int index, u32 type)
{
	assert(gpon_led_force_lock);
	registers[LED_DATA_CFG(index)] = (type << 16) | swc->led->link_act;
	writes++;
}

static int led_trigger_register(struct led_trigger *t)
{
	assert(!active_trigger && !gpon_led_force_lock);
	if (trigger_error)
		return trigger_error;
	active_trigger = t;
	return 0;
}

static void led_trigger_unregister(struct led_trigger *t)
{
	assert(active_trigger == t && !gpon_led_force_lock);
	active_trigger = NULL;
}

static int led_classdev_register(const void *parent, struct led_classdev *cdev)
{
	assert(parent == NULL && !gpon_led_force_lock && active_trigger);
	assert(active_trigger->trigger_type == cdev->trigger_type);
	assert(!strcmp(active_trigger->name, cdev->default_trigger));
	assert(cdev->flags & LED_REJECT_NAME_CONFLICT);
	if (classdev_error)
		return classdev_error;
	assert(active_trigger->activate(cdev) == 0);
	registered++;
	return 0;
}

static void led_classdev_unregister(struct led_classdev *cdev)
{
	assert(!gpon_led_force_lock && active_trigger);
	active_trigger->deactivate(cdev);
	cdev->brightness_set(cdev, LED_OFF);
	unregistered++;
}

#include "luna_switch_led.inc"

int main(void)
{
	struct device_node node = { .ports_present = true, .ports_count = 1,
		.names_count = 1, .ports = { 1 }, .names = { "lan" } };
	struct luna_switch_led *led = &luna_switch_leds[0];
	u32 preset = 0x86420311, baseline = 2u << 16 | leds.link_act;
	unsigned int before;

	node.ports_present = false;
	luna_switch_led_map(&node);
	assert(luna_switch_led_count == 0);
	node.ports_present = true;
	node.names_count = 0;
	luna_switch_led_map(&node);
	assert(luna_switch_led_count == 0);
	node.names_count = 1;
	luna_switch_led_map(&node);
	assert(luna_switch_led_count == 1 && luna_switch_led_mapped(led));
	led->index = led_pon_idx;
	assert(!luna_switch_led_mapped(led));
	led->index = 1;
	led->port = ports.n_copper;
	assert(!luna_switch_led_mapped(led));
	led->port = 1;
	led->type = 32;
	assert(!luna_switch_led_mapped(led));
	led->type = 2;
	registers[0] = preset;
	registers[LED_DATA_CFG(1)] = baseline;
	trigger_error = -1;
	gpon_switch_led_sysfs_init();
	assert(!active_trigger && !writes);
	trigger_error = 0;
	classdev_error = -1;
	gpon_switch_led_sysfs_init();
	assert(active_trigger && !registered && !writes);
	gpon_switch_led_sysfs_exit();
	assert(!active_trigger && !unregistered && !writes);
	classdev_error = 0;
	gpon_switch_led_sysfs_init();
	assert(led->registered && registered == 1 && led->automatic);
	assert(registers[LED_DATA_CFG(1)] == baseline && registers[0] == preset);
	assert(led->cdev.brightness_get(&led->cdev) == LED_OFF);
	registers[ports.p_ablty] = ABLTY_LINK;
	assert(led->cdev.brightness_get(&led->cdev) == LED_OFF);
	registers[ports.p_ablty + 4] = ABLTY_LINK;
	assert(led->cdev.brightness_get(&led->cdev) == 1);
	before = writes;
	led->cdev.brightness_set(&led->cdev, LED_FULL);
	assert(writes == before && registers[LED_DATA_CFG(1)] == baseline);

	active_trigger->deactivate(&led->cdev);
	led->cdev.brightness_set(&led->cdev, LED_OFF);
	assert(!led->automatic && registers[LED_DATA_CFG(1)] == (baseline | BIT(leds.cpu_force_bit)));
	assert(led->cdev.brightness_get(&led->cdev) == LED_OFF);
	assert((registers[0] & ~0xcu) == (preset & ~0xcu));
	led->cdev.brightness_set(&led->cdev, LED_FULL);
	assert(led->cdev.brightness_get(&led->cdev) == 1);
	assert((registers[0] & 0xc) == 4 && (registers[0] & ~0xcu) == (preset & ~0xcu));
	registers[ports.p_ablty + 4] = 0;
	assert(led->cdev.brightness_get(&led->cdev) == 1);
	assert(active_trigger->activate(&led->cdev) == 0);
	assert(led->automatic && registers[LED_DATA_CFG(1)] == baseline);
	assert(led->cdev.brightness_get(&led->cdev) == LED_OFF);
	gpon_switch_led_sysfs_exit();
	assert(!active_trigger && !led->registered && unregistered == 1);
	assert(registers[LED_DATA_CFG(1)] == baseline && !gpon_led_force_lock);
	assert((registers[0] & ~0xcu) == (preset & ~0xcu));
	puts("Switch LED: distinct link/force modes, bounded brightness, shared bits and teardown passed");
	return 0;
}
