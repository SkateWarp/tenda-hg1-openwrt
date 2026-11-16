// SPDX-License-Identifier: GPL-2.0-or-later
/* The GPON driver owns this switch LED block and its shared force words. */
#ifdef CONFIG_LEDS_TRIGGERS
#define LUNA_SWITCH_LED_COUNT 4

struct luna_switch_led {
	struct led_classdev cdev;
	u32 index, type, port;
	bool registered, automatic;
};

static struct luna_switch_led luna_switch_leds[LUNA_SWITCH_LED_COUNT];
static unsigned int luna_switch_led_count;
static struct led_hw_trigger_type luna_switch_led_trigger_type;
static bool luna_switch_led_trigger_registered;

static void __init luna_switch_led_map(struct device_node *node)
{
	u32 ports[LUNA_SWITCH_LED_COUNT];
	const char *labels[LUNA_SWITCH_LED_COUNT];
	int i, n;

	if (!led_nports || !of_find_property(node, "realtek,port-led-ports", NULL))
		return;
	n = of_property_count_u32_elems(node, "realtek,port-led-ports");
	if (n != led_nports || n > ARRAY_SIZE(ports) ||
	    of_property_read_u32_array(node, "realtek,port-led-ports", ports, n) ||
	    of_property_count_strings(node, "realtek,port-led-names") != n ||
	    of_property_read_string_array(node, "realtek,port-led-names", labels, n) != n) {
		pr_warn("luna-gpon: incomplete port LED map; using hardware defaults\n");
		return;
	}
	for (i = 0; i < n; i++) {
		struct luna_switch_led *led = &luna_switch_leds[i];

		led->index = led_ports[2 * i];
		led->type = led_ports[2 * i + 1];
		led->port = ports[i];
		led->cdev.name = labels[i];
	}
	luna_switch_led_count = n;
}

static void luna_switch_led_set(struct led_classdev *cdev, enum led_brightness value)
{
	struct luna_switch_led *led = container_of(cdev, struct luna_switch_led, cdev);
	unsigned int bit = led->index % 16 * 2;
	unsigned long flags;

	spin_lock_irqsave(&gpon_led_force_lock, flags);
	if (led->automatic)
		goto unlock;
	/* Program the force value before selecting it. No other lamp changes. */
	sw_field(gpon_led_force_reg(led->index), bit + 1, bit,
		 value ? LED_FORCE_ON : LED_FORCE_OFF);
	sw_field(LED_DATA_CFG(led->index), swc->led->cpu_force_bit,
		 swc->led->cpu_force_bit, 1);
unlock:
	spin_unlock_irqrestore(&gpon_led_force_lock, flags);
}

static enum led_brightness luna_switch_led_get(struct led_classdev *cdev)
{
	struct luna_switch_led *led = container_of(cdev, struct luna_switch_led, cdev);
	unsigned long flags;
	bool active;

	spin_lock_irqsave(&gpon_led_force_lock, flags);
	if (sw_rd(LED_DATA_CFG(led->index)) & BIT(swc->led->cpu_force_bit))
		active = gpon_led_force_get(led->index) != LED_FORCE_OFF;
	else
		/* A link denotes the automatic pattern, not its blink phase.
		 * eth0 carrier is owned by the CPU MAC, not this copper port. */
		active = sw_rd(swc->sw->p_ablty + led->port * 4) & ABLTY_LINK;
	spin_unlock_irqrestore(&gpon_led_force_lock, flags);
	return active ? cdev->max_brightness : LED_OFF;
}

static void luna_switch_led_auto(struct luna_switch_led *led)
{
	unsigned long flags;

	spin_lock_irqsave(&gpon_led_force_lock, flags);
	gpon_led_port(led->index, led->type);
	led->automatic = true;
	spin_unlock_irqrestore(&gpon_led_force_lock, flags);
}

static int luna_switch_led_activate(struct led_classdev *cdev)
{
	luna_switch_led_auto(container_of(cdev, struct luna_switch_led, cdev));
	return 0;
}

static void luna_switch_led_deactivate(struct led_classdev *cdev)
{
	struct luna_switch_led *led = container_of(cdev, struct luna_switch_led, cdev);
	unsigned long flags;

	/* The LED core drives LED_OFF after releasing the trigger. */
	spin_lock_irqsave(&gpon_led_force_lock, flags);
	led->automatic = false;
	spin_unlock_irqrestore(&gpon_led_force_lock, flags);
}

static struct led_trigger luna_switch_led_trigger = {
	.name = "switch-link",
	.activate = luna_switch_led_activate,
	.deactivate = luna_switch_led_deactivate,
	.trigger_type = &luna_switch_led_trigger_type,
};

static bool luna_switch_led_mapped(const struct luna_switch_led *led)
{
	unsigned int i;

	if (!gpon_led_valid(led->index) || led->index == led_pon_idx ||
	    led->index == led_los_idx || led->type > 31 || !swc->sw ||
	    !swc->sw->p_ablty || led->port >= swc->sw->n_copper ||
	    !led->cdev.name[0] || strchr(led->cdev.name, '/'))
		return false;
	for (i = 0; i < luna_switch_led_count; i++) {
		const struct luna_switch_led *other = &luna_switch_leds[i];

		if (other != led && (led->index == other->index ||
				     !strcmp(led->cdev.name, other->cdev.name)))
			return false;
	}
	return true;
}

static void gpon_switch_led_sysfs_init(void)
{
	unsigned int i;
	int ret;

	if (!luna_switch_led_count)
		return;
	ret = led_trigger_register(&luna_switch_led_trigger);
	if (ret) {
		pr_warn("luna-gpon: switch link trigger unavailable (%d)\n", ret);
		return;
	}
	luna_switch_led_trigger_registered = true;
	for (i = 0; i < luna_switch_led_count; i++) {
		struct luna_switch_led *led = &luna_switch_leds[i];

		if (!luna_switch_led_mapped(led)) {
			pr_warn("luna-gpon: invalid port LED map for channel %u\n", led->index);
			continue;
		}
		led->cdev.max_brightness = 1;
		led->cdev.flags = LED_REJECT_NAME_CONFLICT;
		led->cdev.brightness_set = luna_switch_led_set;
		led->cdev.brightness_get = luna_switch_led_get;
		led->cdev.default_trigger = luna_switch_led_trigger.name;
		led->cdev.trigger_type = &luna_switch_led_trigger_type;
		ret = led_classdev_register(NULL, &led->cdev);
		if (ret) {
			pr_warn("luna-gpon: LED %s not registered (%d)\n", led->cdev.name, ret);
			continue;
		}
		led->registered = true;
	}
}

static void gpon_switch_led_sysfs_exit(void)
{
	unsigned int i;

	for (i = 0; i < luna_switch_led_count; i++) {
		struct luna_switch_led *led = &luna_switch_leds[i];

		if (!led->registered)
			continue;
		led_classdev_unregister(&led->cdev);
		luna_switch_led_auto(led);
		led->registered = false;
	}
	if (luna_switch_led_trigger_registered) {
		led_trigger_unregister(&luna_switch_led_trigger);
		luna_switch_led_trigger_registered = false;
	}
}
#else
static void __init luna_switch_led_map(struct device_node *node) { }
static inline void gpon_switch_led_sysfs_init(void) { }
static inline void gpon_switch_led_sysfs_exit(void) { }
#endif
