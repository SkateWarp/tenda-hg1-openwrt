// SPDX-License-Identifier: GPL-2.0-or-later
/* Execute both production owners against bounded MMIO and LED-core callbacks. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef unsigned int spinlock_t;
#define CONFIG_LEDS_TRIGGERS 1
#define IS_REACHABLE(option) 1
#define IS_ENABLED(option) 1
#define BIT(i) (1u << (i))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, n) ((v) = (n))
#define pr_warn(...) ((void)0)
#define GFP_KERNEL 0
#define ENOMEM 12
#define EINVAL 22
#define LED_REJECT_NAME_CONFLICT BIT(24)
#define LED_FORCE_OFF 0
#define LED_FORCE_ON 1
#define LED_FORCE_BLINK 2
#define LED_BLINK_512MS 4
#define LED_MODE_SEL 0x1e000
#define LED_DATA_CFG(idx) (0x1e004 + 4 * (idx))
#define LED_FORCE_VALUE 0x1e04c
#define LED_BLINK_RATE 0x1e050
#define LED_PARA_EN 0x1e05c
#define LED_IO_EN 0x23014
#define ABLTY_LINK BIT(4)
#define DEFINE_SPINLOCK(l) spinlock_t l
#define DEFINE_MUTEX(l) spinlock_t l
#define spin_lock_init(l) (*(l) = 0)
#define mutex_lock(l) do { assert(!*(l)); *(l) = 1; } while (0)
#define mutex_unlock(l) do { assert(*(l)); *(l) = 0; } while (0)
#define spin_lock_irqsave(l, f) do { (f) = 0; mutex_lock(l); } while (0)
#define spin_unlock_irqrestore(l, f) do { (void)(f); mutex_unlock(l); } while (0)
enum led_brightness { LED_OFF, LED_FULL = 255 };
struct led_trigger;
struct led_hw_trigger_type { int unused; };
struct led_classdev {
	const char *name, *default_trigger;
	unsigned int flags, max_brightness;
	struct led_trigger *trigger;
	struct led_hw_trigger_type *trigger_type;
	void (*brightness_set)(struct led_classdev *, enum led_brightness);
	enum led_brightness (*brightness_get)(struct led_classdev *);
	int (*blink_set)(struct led_classdev *, unsigned long *, unsigned long *);
};
struct led_trigger {
	const char *name;
	int (*activate)(struct led_classdev *);
	void (*deactivate)(struct led_classdev *);
	struct led_hw_trigger_type *trigger_type;
};
struct work_struct { void (*run)(struct work_struct *); bool pending; };
#define INIT_WORK(w, cb) ((w)->run = (cb))
static void schedule_work(struct work_struct *w) { w->pending = true; }
static void cancel_work_sync(struct work_struct *w) { w->pending = false; }
static void flush(struct work_struct *w)
{
	if (w->pending) {
		w->pending = false;
		w->run(w);
	}
}
struct device_node { int id; };
struct device { struct device_node *of_node; };
static struct device_node nic, pon, panelnode, foreign;
static bool old_declaration, available, new_node, matched;
static u32 lan[3] = {1, 2, 1}, optics[2] = {6, 15};
static struct device_node *of_get_child_by_name(struct device_node *n, const char *s)
{
	if (!n) return NULL;
	assert(n == &nic && !strcmp(s, "switch-leds"));
	return new_node ? &panelnode : NULL;
}
static bool of_device_is_compatible(struct device_node *n, const char *s)
{
	return (n == &panelnode && !strcmp(s, "realtek,rtl9602c-switch-panel")) ||
	       (n == &nic && !strcmp(s, "realtek,rtl9602c-nic"));
}
static bool of_device_is_available(struct device_node *n) { return (n == &panelnode || n == &nic) && available; }
static struct device_node *of_get_parent(struct device_node *n) { return n == &panelnode ? &nic : NULL; }
static void of_node_put(struct device_node *n) { (void)n; }
static struct device_node *of_find_node_by_path(const char *s) { assert(!strcmp(s, "/gpon")); return &pon; }
static struct device_node *of_parse_phandle(struct device_node *n, const char *s, int i)
{
	assert(n == &pon && !i && !strcmp(s, "realtek,panel-controller"));
	return matched ? &panelnode : &foreign;
}
static const void *of_find_property(struct device_node *n, const char *s, void *unused)
{
	assert(!unused && n == &pon);
	return old_declaration && !strcmp(s, "realtek,port-leds") ? n : NULL;
}
static int of_property_count_u32_elems(struct device_node *n, const char *s)
{
	assert(n == &panelnode);
	return !strcmp(s, "realtek,port-led") ? 3 : 2;
}
static int of_property_read_u32_array(struct device_node *n, const char *s, u32 *v, unsigned int len)
{
	assert(len == (unsigned int)of_property_count_u32_elems(n, s));
	memcpy(v, len == 3 ? lan : optics, len * sizeof(*v));
	return 0;
}
struct hwio { u32 (*rd)(void *, u32); void (*wr)(void *, u32, u32); void *ctx; };
struct swmap { u32 p_ablty, n_copper; };
struct rtl9602c_eth { u32 *sw; struct swmap *swm; };
static u32 regs[(LED_IO_EN >> 2) + 1], writes;
static u32 rd(void *ctx, u32 r)
{
	assert(ctx == regs && !(r & 3) && r <= LED_IO_EN);
	return regs[r / 4];
}
static void wr(void *ctx, u32 r, u32 v)
{
	(void)rd(ctx, r);
	regs[r / 4] = v;
	writes++;
}
static struct hwio luna_sw_io(void *base) { return (struct hwio){ rd, wr, base }; }

static struct led_classdev *leds[3];
static struct led_trigger *triggers[3];
static unsigned int nleds, ntriggers;
static void select_trigger(struct led_classdev *l, struct led_trigger *t)
{
	if (l->trigger) {
		if (l->trigger->deactivate)
			l->trigger->deactivate(l);
		l->trigger = NULL;
		l->brightness_set(l, LED_OFF);
	}
	if (t) {
		l->trigger = t;
		assert(!t->activate(l));
	}
}
static int led_trigger_register(struct led_trigger *t)
{
	unsigned int i;
	assert(ntriggers < ARRAY_SIZE(triggers));
	triggers[ntriggers++] = t;
	for (i = 0; i < nleds; i++)
		if (!leds[i]->trigger && !strcmp(t->name, leds[i]->default_trigger))
			select_trigger(leds[i], t);
	return 0;
}
static void led_trigger_unregister(struct led_trigger *t)
{
	unsigned int i;
	for (i = 0; i < nleds; i++)
		if (leds[i]->trigger == t)
			select_trigger(leds[i], NULL);
	for (i = 0; i < ntriggers && triggers[i] != t; i++);
	assert(i < ntriggers);
	triggers[i] = triggers[--ntriggers];
}
static void led_set_brightness(struct led_classdev *l, enum led_brightness v) { l->brightness_set(l, v); }
static void led_blink_set(struct led_classdev *l, unsigned long *on, unsigned long *off)
{
	assert(l->blink_set && !l->blink_set(l, on, off));
}
static void led_trigger_event(struct led_trigger *t, enum led_brightness mode)
{
	unsigned int i;
	for (i = 0; i < nleds; i++)
		if (leds[i]->trigger == t)
			led_set_brightness(leds[i], mode);
}
static void led_trigger_blink(struct led_trigger *t, unsigned long on, unsigned long off)
{
	unsigned int i;
	for (i = 0; i < nleds; i++)
		if (leds[i]->trigger == t)
			led_blink_set(leds[i], &on, &off);
}

static union { uint64_t align; char raw[1024]; } panelmem;
static void *devm_kzalloc(struct device *d, size_t sz, int flags)
{
	(void)d; (void)flags;
	assert(sz <= sizeof(panelmem));
	memset(&panelmem, 0, sizeof(panelmem));
	return &panelmem;
}
static struct { void (*fn)(void *); void *ptr; } cleanup[6];
static unsigned int ncleanup;
static int fail_class = -1;
static void *devres_open_group(struct device *d, void *id, int flag)
{
	assert(!ncleanup && !id && flag == GFP_KERNEL); return d;
}
static void devres_remove_group(struct device *d, void *g) { assert(d == g); }
static void devres_release_group(struct device *d, void *g)
{
	assert(d == g);
	while (ncleanup) {
		ncleanup--;
		cleanup[ncleanup].fn(cleanup[ncleanup].ptr);
	}
}
static int devm_add_action_or_reset(struct device *d, void (*fn)(void *), void *ptr)
{
	(void)d;
	assert(ncleanup < ARRAY_SIZE(cleanup));
	cleanup[ncleanup].fn = fn; cleanup[ncleanup++].ptr = ptr;
	return 0;
}
static void drop_trigger(void *t) { led_trigger_unregister(t); }
static int devm_led_trigger_register(struct device *d, struct led_trigger *t)
{
	assert(!led_trigger_register(t));
	return devm_add_action_or_reset(d, drop_trigger, t);
}
static void drop_led(void *p)
{
	struct led_classdev *l = p;
	assert(nleds && leds[nleds - 1] == l);
	select_trigger(l, NULL);
	l->brightness_set(l, LED_OFF);
	nleds--;
}
static int devm_led_classdev_register(struct device *d, struct led_classdev *l)
{
	unsigned int i;
	if ((int)nleds == fail_class)
		return -EINVAL;
	assert(nleds < ARRAY_SIZE(leds));
	leds[nleds++] = l;
	for (i = 0; i < ntriggers; i++)
		if (!strcmp(l->default_trigger, triggers[i]->name))
			select_trigger(l, triggers[i]);
	return devm_add_action_or_reset(d, drop_led, l);
}
#include "rtl9602c_panel.inc"
#include "luna_panel_events.inc"
typedef uint8_t u8;
static bool gpon_leds = true, led_pon_registration_only = true;
static u32 gpon_led_pon_val = ~0u, gpon_led_los_val = ~0u;
static u32 led_pon_idx = 255, led_los_idx = 255;
static void gpon_led_force(unsigned int idx, u32 val) { (void)idx; (void)val; assert(0); }
#include "panel_gpon_state.inc"

static u32 force(u32 n) { return (rd(regs, LED_FORCE_VALUE) >> (2 * n)) & 3u; }
int main(void)
{
	struct device dev = { &nic };
	struct swmap map = { 0x198, 2 };
	struct rtl9602c_eth ep = { regs, &map };
	u32 initial_force = 0xaaa5555au, initial_pad = 0x98764321u;
	u32 initial_lan = 0x1234, initial_los = 0x1357, initial_pon = 0x2468;
	unsigned long on = 20, off = 40;
	unsigned int i;

	assert(!rtl9602c_panel_probe(&dev, &ep) && !writes);
	new_node = true;
	assert(!rtl9602c_panel_probe(&dev, &ep) && !writes);
	available = true;
	assert(rtl9602c_panel_probe(&dev, &ep) == -EINVAL && !writes);
	assert(!rtl9602c_panel_declared(&pon));
	matched = true; old_declaration = true;
	assert(!rtl9602c_panel_declared(&pon));
	assert(rtl9602c_panel_probe(&dev, &ep) == -EINVAL && !writes);
	old_declaration = false;
	assert(rtl9602c_panel_declared(&pon));
	optics[0] = 1;
	assert(!rtl9602c_panel_declared(&pon));
	assert(rtl9602c_panel_probe(&dev, &ep) == -EINVAL && !writes);
	optics[0] = 6;
	regs[LED_FORCE_VALUE/4] = initial_force;
	regs[LED_IO_EN/4] = initial_pad;
	regs[LED_DATA_CFG(1)/4] = initial_lan;
	regs[LED_DATA_CFG(6)/4] = initial_pon;
	regs[LED_DATA_CFG(15)/4] = initial_los;
	for (i = 0; i < 3; i++) {
		fail_class = i;
		assert(rtl9602c_panel_probe(&dev, &ep) == -EINVAL);
		assert(!nleds && !ntriggers && !ncleanup);
		assert(rd(regs, LED_FORCE_VALUE) == initial_force && rd(regs, LED_IO_EN) == initial_pad);
		assert(rd(regs, LED_DATA_CFG(1)) == initial_lan && rd(regs, LED_DATA_CFG(6)) == initial_pon);
		assert(rd(regs, LED_DATA_CFG(15)) == initial_los);
	}
	fail_class = -1;
	assert(!rtl9602c_panel_probe(&dev, &ep) && nleds == 3 && ntriggers == 1);
	assert(!strcmp(leds[0]->name, "lan") && leds[0]->trigger == triggers[0]);
	assert(!leds[1]->trigger && !leds[2]->trigger && !force(6) && !force(15));
	assert(rd(regs, LED_DATA_CFG(1)) == 0x20f78 && !leds[0]->brightness_get(leds[0]));
	regs[0x19c/4] = ABLTY_LINK;
	assert(leds[0]->brightness_get(leds[0]));
	select_trigger(leds[0], NULL);
	led_set_brightness(leds[0], LED_FULL);
	assert(force(1) == LED_FORCE_ON && (rd(regs, LED_DATA_CFG(1)) & BIT(12)));

	luna_panel_external = true;
	luna_panel_events_init();
	assert(ntriggers == 3 && leds[1]->trigger && leds[2]->trigger);
	gpon_led_pon_set(2); gpon_led_pon_set(3); gpon_led_pon_set(4);
	gpon_led_los_set(true);
	flush(&luna_registration.work); flush(&luna_loss.work);
	assert(force(6) == LED_FORCE_BLINK && force(15) == LED_FORCE_BLINK && force(1) == LED_FORCE_ON);
	assert(leds[2]->blink_set(leds[2], &on, &off) == -EINVAL);
	select_trigger(leds[1], NULL);
	assert(!force(6)); select_trigger(leds[1], &luna_registration.trigger);
	assert(force(6) == LED_FORCE_BLINK);
	gpon_led_pon_set(1); gpon_led_pon_set(5);
	gpon_led_los_set(false);
	flush(&luna_registration.work); flush(&luna_loss.work);
	assert(force(6) == LED_FORCE_ON && force(15) == LED_FORCE_OFF && force(1) == LED_FORCE_ON);
	gpon_led_pon_set(7); flush(&luna_registration.work); assert(!force(6));
	gpon_led_los_set(true);
	luna_panel_events_exit();
	assert(!luna_loss.work.pending && !force(6) && !force(15) && ntriggers == 1);
	assert(force(1) == LED_FORCE_ON && nleds == 3);
	luna_panel_publish(&luna_loss, LED_FORCE_OFF);
	assert(!luna_loss.work.pending);
	select_trigger(leds[0], triggers[0]);
	assert(rd(regs, LED_DATA_CFG(1)) == 0x20f78 && leds[0]->brightness_get(leds[0]));
	regs[LED_FORCE_VALUE/4] ^= 3u << 24; /* Another channel changed during ownership. */
	devres_release_group(&dev, &dev);
	assert(!ncleanup && !nleds && !ntriggers);
	assert(rd(regs, LED_FORCE_VALUE) == (initial_force ^ (3u << 24)));
	assert(rd(regs, LED_IO_EN) == initial_pad && rd(regs, LED_DATA_CFG(1)) == initial_lan);
	assert(rd(regs, LED_DATA_CFG(6)) == initial_pon && rd(regs, LED_DATA_CFG(15)) == initial_los);
	puts("switch panel ownership, rollback and optical trigger lifecycle passed");
	return 0;
}
