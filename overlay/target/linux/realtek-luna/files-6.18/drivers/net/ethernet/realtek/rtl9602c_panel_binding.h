/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RTL9602C_PANEL_BINDING_H
#define RTL9602C_PANEL_BINDING_H

struct rtl9602c_led_map {
	u32 lan[3];
	u32 optics[2];
};

static bool rtl9602c_panel_read_map(struct device_node *node, struct rtl9602c_led_map *m)
{
	if (of_property_count_u32_elems(node, "realtek,port-led") != ARRAY_SIZE(m->lan) ||
	    of_property_count_u32_elems(node, "realtek,optical-leds") != ARRAY_SIZE(m->optics) ||
	    of_property_read_u32_array(node, "realtek,port-led", m->lan, ARRAY_SIZE(m->lan)) ||
	    of_property_read_u32_array(node, "realtek,optical-leds", m->optics, ARRAY_SIZE(m->optics)))
		return false;

	return m->lan[0] < 16 && m->lan[1] <= 31 && m->lan[2] < 2 &&
	       m->optics[0] < 16 && m->optics[1] < 16 && m->optics[0] != m->optics[1] &&
	       m->lan[0] != m->optics[0] && m->lan[0] != m->optics[1];
}

/* The old optical module reads these properties directly from /gpon. */
static bool rtl9602c_panel_matches(struct device_node *gpon, struct device_node *panel)
{
	return gpon && panel && of_device_is_compatible(panel, "realtek,rtl9602c-switch-panel") &&
	       of_device_is_available(panel) && !of_find_property(gpon, "realtek,pon-led", NULL) &&
	       !of_find_property(gpon, "realtek,los-led", NULL) &&
	       !of_find_property(gpon, "realtek,port-leds", NULL);
}

static inline bool rtl9602c_panel_exclusive(struct device_node *panel)
{
	struct device_node *gpon = of_find_node_by_path("/gpon");
	struct device_node *owner = of_parse_phandle(gpon, "realtek,panel-controller", 0);
	bool exclusive = owner == panel && rtl9602c_panel_matches(gpon, panel);

	of_node_put(owner);
	of_node_put(gpon);
	return exclusive;
}

static inline bool rtl9602c_panel_declared(struct device_node *gpon)
{
	struct device_node *panel = of_parse_phandle(gpon, "realtek,panel-controller", 0);
	struct device_node *nic = of_get_parent(panel);
	struct device_node *child = of_get_child_by_name(nic, "switch-leds");
	struct rtl9602c_led_map map;
	bool valid = child == panel && rtl9602c_panel_matches(gpon, panel) &&
		     of_device_is_available(nic) && of_device_is_compatible(nic, "realtek,rtl9602c-nic") &&
		     rtl9602c_panel_read_map(panel, &map);

	of_node_put(child);

	of_node_put(nic);
	of_node_put(panel);
	return valid;
}
#endif
