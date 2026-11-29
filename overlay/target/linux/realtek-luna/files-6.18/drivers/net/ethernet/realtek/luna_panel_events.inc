// SPDX-License-Identifier: GPL-2.0-or-later
/* Optical state belongs to GPON; the LED class provider owns the hardware. */
#include "rtl9602c_panel_binding.h"

static bool luna_panel_external;

#ifdef CONFIG_LEDS_TRIGGERS
struct luna_panel_event {
	struct led_trigger trigger;
	struct work_struct work;
	u32 mode;
	bool registered;
};

static DEFINE_SPINLOCK(luna_panel_event_lock);
static DEFINE_MUTEX(luna_panel_emit_lock);

static int luna_panel_replay(struct led_classdev *led)
{
	struct luna_panel_event *event = container_of(led->trigger, struct luna_panel_event, trigger);
	unsigned long on = 512, off = 512;
	u32 mode;

	mutex_lock(&luna_panel_emit_lock);
	mode = READ_ONCE(event->mode);
	if (mode == LED_FORCE_BLINK)
		led_blink_set(led, &on, &off);
	else
		led_set_brightness(led, mode == LED_FORCE_ON ? led->max_brightness : LED_OFF);
	mutex_unlock(&luna_panel_emit_lock);
	return 0;
}

static struct luna_panel_event luna_registration = {
	.trigger = { .name = "gpon-registration", .activate = luna_panel_replay },
};
static struct luna_panel_event luna_loss = {
	.trigger = { .name = "gpon-loss", .activate = luna_panel_replay },
};
static struct luna_panel_event * const luna_panel_events[] = { &luna_registration, &luna_loss };

static void luna_panel_emit(struct work_struct *work)
{
	struct luna_panel_event *event = container_of(work, struct luna_panel_event, work);
	u32 mode;

	mutex_lock(&luna_panel_emit_lock);
	mode = READ_ONCE(event->mode);
	if (mode == LED_FORCE_BLINK)
		led_trigger_blink(&event->trigger, 512, 512);
	else {
		/* OFF stops software blinking on other LEDs selected from LuCI. */
		led_trigger_event(&event->trigger, LED_OFF);
		if (mode == LED_FORCE_ON)
			led_trigger_event(&event->trigger, LED_FULL);
	}
	mutex_unlock(&luna_panel_emit_lock);
}

static void luna_panel_publish(struct luna_panel_event *event, u32 mode)
{
	unsigned long flags;

	spin_lock_irqsave(&luna_panel_event_lock, flags);
	WRITE_ONCE(event->mode, mode);
	if (event->registered)
		schedule_work(&event->work);
	spin_unlock_irqrestore(&luna_panel_event_lock, flags);
}

static void luna_panel_events_init(void)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(luna_panel_events); i++) {
		struct luna_panel_event *event = luna_panel_events[i];
		unsigned long flags;
		int ret;

		INIT_WORK(&event->work, luna_panel_emit);
		ret = led_trigger_register(&event->trigger);
		if (ret) {
			pr_warn("luna-gpon: cannot register %s (%d)\n", event->trigger.name, ret);
			continue;
		}
		spin_lock_irqsave(&luna_panel_event_lock, flags);
		event->registered = true;
		schedule_work(&event->work);
		spin_unlock_irqrestore(&luna_panel_event_lock, flags);
	}
}

static void luna_panel_events_exit(void)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(luna_panel_events); i++) {
		struct luna_panel_event *event = luna_panel_events[i];
		unsigned long flags;
		bool registered;

		spin_lock_irqsave(&luna_panel_event_lock, flags);
		registered = event->registered;
		event->registered = false;
		spin_unlock_irqrestore(&luna_panel_event_lock, flags);
		if (registered) {
			cancel_work_sync(&event->work);
			led_trigger_unregister(&event->trigger);
		}
	}
}
#else
#define luna_panel_publish(event, mode) do { } while (0)
static inline void luna_panel_events_init(void) { }
static inline void luna_panel_events_exit(void) { }
#endif
