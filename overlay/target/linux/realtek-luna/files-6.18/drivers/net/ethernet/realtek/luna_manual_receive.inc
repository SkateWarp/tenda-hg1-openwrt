/* SPDX-License-Identifier: GPL-2.0-only */
/* Resource inventory for manual treatment. Tags remain untouched; typed MIB
 * relationships and administrative state still determine the receiving GEMs.
 * The caller holds luna_omci_lock while compiling, and the FSM owns the result. */
static struct {
	struct { u16 gem; u8 attributes; } port[OMCI_POLICY_ROUTES];
	unsigned int count;
	u16 requested_class, uni_class, uni_inst;
	bool endpoint_found;
	int error;
} luna_manual_receive;

static int luna_manual_receive_probe(void *ctx, const struct omci_service_route *route)
{
	bool *veip = ctx;

	if (route->uni_class == 329 && !(route->flags & OMCI_SERVICE_LOCKED))
		*veip = true;
	return 0;
}

static int luna_manual_receive_route(void *ctx, const struct omci_service_route *route)
{
	unsigned int i;
	u8 attributes = 2;

	(void)ctx;
	if (route->uni_class != luna_manual_receive.uni_class ||
	    (route->flags & OMCI_SERVICE_LOCKED))
		return 0;
	if (luna_manual_receive.endpoint_found &&
	    luna_manual_receive.uni_inst != route->uni_inst)
		return -ENOTUNIQ;
	luna_manual_receive.endpoint_found = true;
	luna_manual_receive.uni_inst = route->uni_inst;
	if (route->gem_port == gpon_omcc_gem_port)
		return -EADDRINUSE;
	if (!(route->direction & 2))
		return 0;
	if ((route->flags & (OMCI_SERVICE_MULTICAST | OMCI_SERVICE_BROADCAST)) ||
	    route->gem_port == GPON_MCAST_GEM)
		attributes |= 1;
	for (i = 0; i < luna_manual_receive.count; i++)
		if (luna_manual_receive.port[i].gem == route->gem_port) {
			luna_manual_receive.port[i].attributes |= attributes;
			return 0;
		}
	if (luna_manual_receive.count == ARRAY_SIZE(luna_manual_receive.port))
		return -ENOSPC;
	i = luna_manual_receive.count++;
	luna_manual_receive.port[i].gem = route->gem_port;
	luna_manual_receive.port[i].attributes = attributes;
	return 0;
}

static void luna_manual_receive_compile(void)
{
	struct omci_service_graph_stats stats;
	bool veip = false;
	int rc;

	memset(&luna_manual_receive, 0, sizeof(luna_manual_receive));
	luna_manual_receive.requested_class = READ_ONCE(hg1_packet_uni);
	luna_manual_receive.error = -ENODEV;
	if (!luna_hg1 || !luna_omci.onu)
		return;
	/* Discover the preferred class before checking instance ambiguity. Two
	 * unused Ethernet UNIs must not hide a later usable VEIP. */
	rc = omci_service_graph_walk(luna_omci.onu, luna_manual_receive_probe, &veip, &stats);
	if (!rc) {
		luna_manual_receive.uni_class = luna_manual_receive.requested_class;
		if (!luna_manual_receive.uni_class)
			luna_manual_receive.uni_class = veip ? 329 : 11;
		rc = omci_service_graph_walk(luna_omci.onu, luna_manual_receive_route, NULL, &stats);
	}
	if (!rc && !luna_manual_receive.endpoint_found)
		rc = -ENOENT;
	luna_manual_receive.error = rc;
	if (rc)
		luna_manual_receive.count = 0;
}

static u8 luna_manual_receive_attributes(u16 gem)
{
	unsigned int i;

	if (READ_ONCE(luna_packet_enabled) || luna_manual_receive.error ||
	    READ_ONCE(hg1_packet_uni) != luna_manual_receive.requested_class)
		return 0;
	for (i = 0; i < luna_manual_receive.count; i++)
		if (luna_manual_receive.port[i].gem == gem)
			return luna_manual_receive.port[i].attributes;
	return 0;
}
