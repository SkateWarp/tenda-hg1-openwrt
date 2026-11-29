// SPDX-License-Identifier: GPL-2.0-or-later
/* Only the board binding below grants ownership of these RTL9602C switch
 * channels. The optical module reports registration and loss as LED triggers. */
#if IS_ENABLED(CONFIG_RTL9602C_SWITCH_PANEL) && IS_REACHABLE(CONFIG_LEDS_CLASS) && defined(CONFIG_LEDS_TRIGGERS)
#include "rtl9602c_panel_binding.h"
struct rtl9602c_panel;
struct rtl9602c_lamp {
	struct led_classdev led;
	struct rtl9602c_panel *panel;
	u32 index;
};

struct rtl9602c_panel_word {
	u32 offset, mask, saved;
};

struct rtl9602c_panel {
	struct hwio io;
	spinlock_t lock;
	struct rtl9602c_lamp lamps[3];
	struct led_hw_trigger_type copper_type;
	struct led_trigger copper_trigger;
	u32 port_type, ability;
	bool automatic;
	struct rtl9602c_panel_word words[8];
};

static void rtl9602c_panel_bits(struct rtl9602c_panel *p, u32 reg, u32 mask, u32 val)
{
	u32 old = p->io.rd(p->io.ctx, reg);

	p->io.wr(p->io.ctx, reg, (old & ~mask) | (val & mask));
}

static void rtl9602c_lamp_force(struct rtl9602c_lamp *lamp, u32 mode)
{
	unsigned int shift = lamp->index * 2;

	rtl9602c_panel_bits(lamp->panel, LED_FORCE_VALUE, 3u << shift, mode << shift);
}

static void rtl9602c_lamp_set(struct led_classdev *led, enum led_brightness value)
{
	struct rtl9602c_lamp *lamp = container_of(led, struct rtl9602c_lamp, led);
	struct rtl9602c_panel *p = lamp->panel;
	unsigned long flags;

	spin_lock_irqsave(&p->lock, flags);
	if (lamp != &p->lamps[0] || !p->automatic) {
		rtl9602c_lamp_force(lamp, value ? LED_FORCE_ON : LED_FORCE_OFF);
		if (lamp == &p->lamps[0])
			rtl9602c_panel_bits(p, LED_DATA_CFG(lamp->index), BIT(12), BIT(12));
	}
	spin_unlock_irqrestore(&p->lock, flags);
}

static enum led_brightness rtl9602c_lamp_get(struct led_classdev *led)
{
	struct rtl9602c_lamp *lamp = container_of(led, struct rtl9602c_lamp, led);
	struct rtl9602c_panel *p = lamp->panel;
	unsigned long flags;
	bool lit;

	spin_lock_irqsave(&p->lock, flags);
	if (lamp == &p->lamps[0] && !(p->io.rd(p->io.ctx, LED_DATA_CFG(lamp->index)) & BIT(12)))
		lit = p->io.rd(p->io.ctx, p->ability) & ABLTY_LINK;
	else
		lit = (p->io.rd(p->io.ctx, LED_FORCE_VALUE) >> (2 * lamp->index)) & 3;
	spin_unlock_irqrestore(&p->lock, flags);
	return lit ? led->max_brightness : LED_OFF;
}

static int rtl9602c_optical_blink(struct led_classdev *led, unsigned long *on, unsigned long *off)
{
	struct rtl9602c_lamp *lamp = container_of(led, struct rtl9602c_lamp, led);
	unsigned long flags;

	if (*on != 512 || *off != 512)
		return -EINVAL;
	spin_lock_irqsave(&lamp->panel->lock, flags);
	rtl9602c_lamp_force(lamp, LED_FORCE_BLINK);
	spin_unlock_irqrestore(&lamp->panel->lock, flags);
	return 0;
}

static int rtl9602c_copper_activate(struct led_classdev *led)
{
	struct rtl9602c_lamp *lamp = container_of(led, struct rtl9602c_lamp, led);
	struct rtl9602c_panel *p = lamp->panel;
	unsigned long flags;

	spin_lock_irqsave(&p->lock, flags);
	p->io.wr(p->io.ctx, LED_DATA_CFG(lamp->index), (p->port_type << 16) | 0xf78);
	p->automatic = true;
	spin_unlock_irqrestore(&p->lock, flags);
	return 0;
}

static void rtl9602c_copper_deactivate(struct led_classdev *led)
{
	struct rtl9602c_lamp *lamp = container_of(led, struct rtl9602c_lamp, led);
	unsigned long flags;

	spin_lock_irqsave(&lamp->panel->lock, flags);
	lamp->panel->automatic = false;
	spin_unlock_irqrestore(&lamp->panel->lock, flags);
}

static void rtl9602c_panel_restore(void *data)
{
	struct rtl9602c_panel *p = data;
	unsigned long flags;
	int i;

	spin_lock_irqsave(&p->lock, flags);
	for (i = ARRAY_SIZE(p->words) - 1; i >= 0; i--)
		rtl9602c_panel_bits(p, p->words[i].offset, p->words[i].mask, p->words[i].saved);
	spin_unlock_irqrestore(&p->lock, flags);
}

static void rtl9602c_panel_start(struct rtl9602c_panel *p)
{
	u32 outputs = 0, force = 0;
	int i;

	for (i = 0; i < ARRAY_SIZE(p->lamps); i++) {
		u32 idx = p->lamps[i].index;
		outputs |= BIT(idx);
		force |= 3u << (2 * idx);
		p->words[5 + i].offset = LED_DATA_CFG(idx);
		p->words[5 + i].mask = ~0u;
	}
	p->words[0] = (struct rtl9602c_panel_word){ LED_MODE_SEL, BIT(0) };
	p->words[1] = (struct rtl9602c_panel_word){ LED_PARA_EN, BIT(19) | BIT(18) | (outputs << 1) };
	p->words[2] = (struct rtl9602c_panel_word){ LED_IO_EN, BIT(17) | outputs };
	p->words[3] = (struct rtl9602c_panel_word){ LED_BLINK_RATE, 7u << 12 };
	p->words[4] = (struct rtl9602c_panel_word){ LED_FORCE_VALUE, force };
	for (i = 0; i < ARRAY_SIZE(p->words); i++)
		p->words[i].saved = p->io.rd(p->io.ctx, p->words[i].offset);
	rtl9602c_panel_bits(p, LED_MODE_SEL, BIT(0), 0);
	rtl9602c_panel_bits(p, LED_BLINK_RATE, 7u << 12, LED_BLINK_512MS << 12);
	for (i = 1; i < ARRAY_SIZE(p->lamps); i++) {
		rtl9602c_lamp_force(&p->lamps[i], LED_FORCE_OFF);
		p->io.wr(p->io.ctx, LED_DATA_CFG(p->lamps[i].index), (0x1bu << 16) | BIT(12));
	}
	rtl9602c_copper_activate(&p->lamps[0].led);
	rtl9602c_panel_bits(p, LED_PARA_EN, p->words[1].mask, outputs << 1);
	rtl9602c_panel_bits(p, LED_IO_EN, p->words[2].mask, outputs);
}

static int rtl9602c_panel_probe(struct device *dev, struct rtl9602c_eth *ep)
{
	static const char * const names[] = { "lan", "green:pon", "red:los" };
	static const char * const triggers[] = { "switch-link", "gpon-registration", "gpon-loss" };
	struct device_node *np = of_get_child_by_name(dev->of_node, "switch-leds");
	struct rtl9602c_panel *p;
	struct rtl9602c_led_map map;
	void *group;
	int ret, i;

	if (!np)
		return 0;
	if (!of_device_is_available(np)) {
		of_node_put(np);
		return 0;
	}
	ret = rtl9602c_panel_exclusive(np) && rtl9602c_panel_read_map(np, &map);
	of_node_put(np);
	if (!ret || !ep->sw || !ep->swm->p_ablty || map.lan[2] >= ep->swm->n_copper)
		return -EINVAL;
	group = devres_open_group(dev, NULL, GFP_KERNEL);
	if (!group)
		return -ENOMEM;
	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p) {
		ret = -ENOMEM;
		goto fail;
	}
	spin_lock_init(&p->lock);
	p->io = luna_sw_io(ep->sw);
	p->port_type = map.lan[1];
	p->ability = ep->swm->p_ablty + 4 * map.lan[2];
	p->copper_trigger.name = triggers[0];
	p->copper_trigger.activate = rtl9602c_copper_activate;
	p->copper_trigger.deactivate = rtl9602c_copper_deactivate;
	p->copper_trigger.trigger_type = &p->copper_type;
	for (i = 0; i < ARRAY_SIZE(p->lamps); i++) {
		struct rtl9602c_lamp *lamp = &p->lamps[i];

		lamp->panel = p;
		lamp->index = i ? map.optics[i - 1] : map.lan[0];
		lamp->led.name = names[i];
		lamp->led.default_trigger = triggers[i];
		lamp->led.flags = LED_REJECT_NAME_CONFLICT;
		lamp->led.max_brightness = 1;
		lamp->led.brightness_get = rtl9602c_lamp_get;
		lamp->led.brightness_set = rtl9602c_lamp_set;
		if (i)
			lamp->led.blink_set = rtl9602c_optical_blink;
		else
			lamp->led.trigger_type = &p->copper_type;
	}
	rtl9602c_panel_start(p);
	ret = devm_add_action_or_reset(dev, rtl9602c_panel_restore, p);
	if (ret)
		goto fail;
	ret = devm_led_trigger_register(dev, &p->copper_trigger);
	if (ret)
		goto fail;
	for (i = 0; i < ARRAY_SIZE(p->lamps); i++) {
		ret = devm_led_classdev_register(dev, &p->lamps[i].led);
		if (ret)
			goto fail;
	}
	devres_remove_group(dev, group);
	return 0;
fail:
	devres_release_group(dev, group);
	return ret;
}
#else
static int rtl9602c_panel_probe(struct device *dev, struct rtl9602c_eth *ep) { return 0; }
#endif
