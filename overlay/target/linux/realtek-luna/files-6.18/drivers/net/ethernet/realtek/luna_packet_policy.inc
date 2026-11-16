/* SPDX-License-Identifier: GPL-2.0-only */
/* The FSM owns candidate construction and hardware reconciliation. This lock
 * protects only immutable packet policy and its confirmed owner map. Never
 * hold it across MMIO, an OMCI model lock or a NIC callback. TX takes its ring
 * lock before final validation; retirement withdraws here before tx_idle. */
static DEFINE_SPINLOCK(luna_packet_lock);
static struct omci_policy_runtime luna_packet_runtime;
static struct omci_service_policy luna_packet_candidate;
static u16 luna_packet_class, luna_packet_inst;
static int luna_packet_error;
static unsigned short hg1_packet_uni;
static u16 luna_packet_requested_class;
static bool luna_packet_alloc_by_omci;
static struct omci_wire_endpoints luna_packet_endpoints;
static bool luna_packet_wire_candidate;

#define LUNA_PACKET_BOTH_UNIS 65535

bool luna_gpon_packet_wire_mode(void)
{
	return luna_hg1 && !READ_ONCE(luna_packet_enabled) &&
	       READ_ONCE(hg1_packet_uni) == LUNA_PACKET_BOTH_UNIS;
}
EXPORT_SYMBOL(luna_gpon_packet_wire_mode);

static bool luna_packet_managed(void)
{
	return READ_ONCE(luna_packet_enabled) || luna_gpon_packet_wire_mode();
}

static void luna_packet_withdraw(void)
{
	unsigned long flags;

	WRITE_ONCE(luna_receive_admitted, false);
	spin_lock_irqsave(&luna_packet_lock, flags);
	omci_runtime_withdraw(&luna_packet_runtime);
	spin_unlock_irqrestore(&luna_packet_lock, flags);
}

static void luna_packet_withdraw_flow(u8 flow)
{
	unsigned long flags;

	WRITE_ONCE(luna_receive_admitted, false);
	spin_lock_irqsave(&luna_packet_lock, flags);
	omci_runtime_withdraw_flow(&luna_packet_runtime, flow);
	spin_unlock_irqrestore(&luna_packet_lock, flags);
}

void luna_gpon_packet_enable(bool enable)
{
	unsigned long flags;

	spin_lock_irqsave(&luna_packet_lock, flags);
	if (luna_packet_enabled != enable) {
		omci_runtime_withdraw(&luna_packet_runtime);
		WRITE_ONCE(luna_packet_enabled, enable);
	}
	spin_unlock_irqrestore(&luna_packet_lock, flags);
}
EXPORT_SYMBOL(luna_gpon_packet_enable);

static int hg1_packet_uni_set(const char *value, const struct kernel_param *kp)
{
	unsigned short selected;
	unsigned long flags;
	int rc = kstrtou16(value, 0, &selected);

	if (rc)
		return rc;
	if (selected != 0 && selected != 11 && selected != 329 &&
	    selected != LUNA_PACKET_BOTH_UNIS)
		return -EINVAL;
	spin_lock_irqsave(&luna_packet_lock, flags);
	if (*(unsigned short *)kp->arg != selected) {
		omci_runtime_withdraw(&luna_packet_runtime);
		WRITE_ONCE(*(unsigned short *)kp->arg, selected);
	}
	spin_unlock_irqrestore(&luna_packet_lock, flags);
	return 0;
}
static const struct kernel_param_ops hg1_packet_uni_ops = {
	.set = hg1_packet_uni_set,
	.get = param_get_ushort,
};
module_param_cb(hg1_packet_uni, &hg1_packet_uni_ops, &hg1_packet_uni, 0600);
MODULE_PARM_DESC(hg1_packet_uni, "HG1 packet endpoint: 0=prefer VEIP; 329=VEIP; 11=Ethernet UNI; 65535=both in passthrough");

#include "luna_manual_receive.inc"

static int luna_select_wire_endpoint(const struct omci_service_route *path)
{
	bool *present;
	u16 *instance;

	switch (path->uni_class) {
	case 11:
		present = &luna_packet_endpoints.ethernet_present;
		instance = &luna_packet_endpoints.ethernet;
		break;
	case 329:
		present = &luna_packet_endpoints.veip_present;
		instance = &luna_packet_endpoints.veip;
		break;
	default:
		return -EINVAL;
	}
	if (*present && *instance != path->uni_inst)
		return -ENOTUNIQ;
	*present = true;
	*instance = path->uni_inst;
	return 0;
}

static bool luna_packet_selects(const struct omci_service_route *route)
{
	if (luna_packet_wire_candidate)
		return omci_wire_contains(&luna_packet_endpoints, route);
	return route->uni_class == luna_packet_class && route->uni_inst == luna_packet_inst;
}

/* Caller holds luna_omci_lock. The HG1 has one physical Ethernet endpoint.
 * Auto prefers a usable VEIP, as HGUs can retain inactive PPTP bridge paths.
 * More than one instance of the selected class is an ambiguity, not a guess. */
static unsigned int luna_packet_compile(struct omci_vlan_service *services, unsigned int max)
{
	const struct omci_service_policy *p = &luna_packet_candidate;
	u16 selected = READ_ONCE(hg1_packet_uni), instance = 0;
	bool wire = luna_gpon_packet_wire_mode();
	unsigned int i, count = 0;
	bool found = false;

	luna_packet_class = 0;
	luna_packet_requested_class = selected;
	luna_packet_wire_candidate = wire;
	memset(&luna_packet_endpoints, 0, sizeof(luna_packet_endpoints));
	luna_packet_alloc_by_omci = luna_omci.onu && omci_farend_alloc_by_omci(luna_omci.onu);
	luna_packet_error = luna_omci.onu ?
		omci_service_policy_build(luna_omci.onu, &luna_packet_candidate) : -ENODEV;
	if (luna_packet_error)
		return 0;
	if (selected == LUNA_PACKET_BOTH_UNIS && !wire) {
		luna_packet_error = -EINVAL;
		return 0;
	}
	if (!selected) {
		selected = 11;
		for (i = 0; i < p->routes; i++)
			if (p->route[i].path.uni_class == 329 && !p->route[i].blocked &&
			    !(p->route[i].path.flags & OMCI_SERVICE_LOCKED)) {
				selected = 329;
				break;
			}
	}
	for (i = 0; i < p->routes; i++) {
		const struct omci_policy_route *r = &p->route[i];

		if ((!wire && (r->path.uni_class != selected || r->blocked)) ||
		    (r->path.flags & OMCI_SERVICE_LOCKED))
			continue;
		/* The management GEM is owned by the OMCC installer. A data-path
		 * reference cannot create another CAM row for that wire identifier. */
		if (r->path.gem_port == gpon_omcc_gem_port) {
			luna_packet_error = -EADDRINUSE;
			return 0;
		}
		if (wire) {
			luna_packet_error = luna_select_wire_endpoint(&r->path);
			if (luna_packet_error)
				return 0;
		} else if (found && instance != r->path.uni_inst) {
			luna_packet_error = -ENOTUNIQ;
			return 0;
		}
		instance = r->path.uni_inst;
		found = true;
		/* The existing auxiliary owner needs an upstream allocation.
		 * Downstream-only paths can use an independently installed DS owner. */
		if (!r->blocked && (r->path.direction & 1) && (r->path.flags & OMCI_SERVICE_ALLOC_KNOWN) &&
		    r->path.gem_port != GPON_MCAST_GEM) {
			if (count >= max) {
				luna_packet_error = -ENOSPC;
				return 0;
			}
			omci_service_resource(luna_omci.onu, &r->path, &services[count++]);
		}
	}
	if (!found) {
		luna_packet_error = -ENOENT;
		return 0;
	}
	luna_packet_class = selected;
	luna_packet_inst = instance;
	return count;
}

static bool luna_packet_requests_alloc(u16 alloc)
{
	unsigned int i;

	if (!luna_packet_managed() || luna_packet_error || !luna_packet_alloc_by_omci)
		return false;
	for (i = 0; i < luna_packet_candidate.routes; i++) {
		const struct omci_policy_route *r = &luna_packet_candidate.route[i];

		if (!r->blocked && !(r->path.flags & OMCI_SERVICE_LOCKED) &&
		    r->path.gem_port != GPON_MCAST_GEM && r->path.gem_port != gpon_omcc_gem_port &&
		    (r->path.flags & OMCI_SERVICE_ALLOC_KNOWN) && (r->path.direction & 1) &&
		    luna_packet_selects(&r->path) &&
		    r->path.alloc_id == alloc)
			return true;
	}
	return false;
}

static void luna_packet_candidate_withdraw(void)
{
	unsigned long flags;
	bool same_endpoints;

	spin_lock_irqsave(&luna_packet_lock, flags);
	if (luna_packet_wire_candidate)
		same_endpoints = !memcmp(&luna_packet_endpoints, &luna_packet_runtime.endpoints,
					 sizeof(luna_packet_endpoints));
	else
		same_endpoints = luna_packet_class == luna_packet_runtime.uni_class &&
				 luna_packet_inst == luna_packet_runtime.uni_inst;
	if (luna_packet_error || luna_packet_wire_candidate != luna_packet_runtime.wire || !same_endpoints ||
	    memcmp(&luna_packet_candidate, &luna_packet_runtime.policy, sizeof(luna_packet_candidate)))
		omci_runtime_withdraw(&luna_packet_runtime);
	spin_unlock_irqrestore(&luna_packet_lock, flags);
}

static bool luna_packet_ds_owner(u8 flow, u16 gem)
{
	unsigned long flags;
	bool valid;

	spin_lock_irqsave(&luna_rx_binding_lock, flags);
	valid = luna_rx_valid[flow] && luna_rx_gem[flow] == gem;
	spin_unlock_irqrestore(&luna_rx_binding_lock, flags);
	return valid;
}

static u8 luna_packet_downstream_attributes(u16 gem)
{
	unsigned int i;
	u8 attributes = 0;

	if (!luna_packet_managed())
		return luna_manual_receive_attributes(gem);
	if (luna_packet_error || READ_ONCE(hg1_packet_uni) != luna_packet_requested_class ||
	    luna_packet_wire_candidate != luna_gpon_packet_wire_mode())
		return 0;
	for (i = 0; i < luna_packet_candidate.routes; i++) {
		const struct omci_policy_route *r = &luna_packet_candidate.route[i];

		if ((!luna_packet_wire_candidate && r->blocked) || (r->path.flags & OMCI_SERVICE_LOCKED) ||
		    !(r->path.direction & 2) || r->path.gem_port != gem ||
		    !luna_packet_selects(&r->path))
			continue;
		attributes |= 2;
		if ((r->path.flags & (OMCI_SERVICE_MULTICAST | OMCI_SERVICE_BROADCAST)) ||
		    gem == GPON_MCAST_GEM)
			attributes |= 1;
	}
	return attributes;
}

/* A downstream path does not depend on an upstream allocation grant. Existing
 * bidirectional/default owners take precedence, so a wire GEM has one CAM.
 * Limit new installation to one per poll; failed owners stay reserved. */
static void luna_packet_downstream_sync(void)
{
	unsigned int i, k;
	bool managed = luna_packet_managed();
	unsigned int count = managed ? luna_packet_candidate.routes : luna_manual_receive.count;

	for (i = 0; i < LUNA_SVC_N; i++) {
		u8 attributes;

		if (!luna_svc_owned[i] || !luna_svc_downstream[i])
			continue;
		attributes = luna_packet_downstream_attributes(luna_svc_gem[i]);
		if (!luna_svc_ready[i] || !attributes ||
		    attributes != luna_ds_crypto.attributes[luna_svc_flow(i)])
			luna_svc_teardown(i);
	}
	if (managed != luna_packet_managed() ||
	    (managed ? luna_packet_error : luna_manual_receive.error))
		return;
	for (k = 0; k < count; k++) {
		u16 gem = managed ? luna_packet_candidate.route[k].path.gem_port :
				     luna_manual_receive.port[k].gem;
		u8 attributes = luna_packet_downstream_attributes(gem);
		int rc;

		if (!attributes)
			continue;
		for (i = 0; i < LUNA_DS_FLOWS; i++)
			if (luna_ds_crypto.state[i] != LUNA_DS_UNUSED && luna_ds_crypto.port[i] == gem)
				break;
		if (i != LUNA_DS_FLOWS)
			continue;
		for (i = 0; i < LUNA_SVC_N; i++) {
			if (luna_svc_owned[i])
				continue;
			rc = luna_svc_downstream_install(i, gem, attributes);
			if (rc == -EBUSY)
				continue;
			if (rc && rc != -EAGAIN)
				pr_warn_ratelimited("luna-gpon: downstream GEM %u install failed (%d)\n", gem, rc);
			return;
		}
	}
}

/* Receiving on a confirmed downstream-only owner must not authorize WAN
 * transmission. The NIC uses a separate receive gate and still validates its
 * descriptor's binding before delivering the frame. */
static bool luna_manual_receive_installed(void)
{
	unsigned int i;

	if (luna_manual_receive_attributes(GPON_MCAST_GEM) &&
	    luna_packet_ds_owner(GPON_MCAST_FLOW, GPON_MCAST_GEM))
		return true;
	for (i = 0; i < LUNA_SVC_N; i++)
		if (luna_svc_owned[i] && luna_svc_downstream[i] && luna_svc_ready[i] &&
		    luna_manual_receive_attributes(luna_svc_gem[i]) &&
		    luna_packet_ds_owner(luna_svc_flow(i), luna_svc_gem[i]))
			return true;
	return false;
}

/* Resource readback is performed by the existing owners. A model route alone
 * never grants admission. No hardware or NIC calls run under packet_lock. */
static bool luna_packet_publish(void)
{
	struct omci_runtime_owner owners[LUNA_SVC_N + 2];
	unsigned int i, n = 0;
	unsigned long flags;
	bool active;

	if (luna_packet_error) {
		luna_packet_withdraw();
		return false;
	}
	if (luna_data.armed.installed && luna_data.armed.gem != gpon_omcc_gem_port &&
	    luna_data.armed.gem != GPON_MCAST_GEM)
		owners[n++] = (struct omci_runtime_owner) {
			luna_data.armed.gem, luna_data.armed.alloc, GPON_DATA_FLOW,
			1 | (luna_packet_ds_owner(GPON_DATA_FLOW, luna_data.armed.gem) ? 2 : 0)
		};
	for (i = 0; i < LUNA_SVC_N; i++) {
		int a = luna_alloc_slot(luna_svc_tcont[i]);

		if (luna_svc_owned[i] && luna_svc_ready[i] && luna_svc_downstream[i]) {
			if (luna_svc_gem[i] != gpon_omcc_gem_port &&
			    luna_packet_ds_owner(luna_svc_flow(i), luna_svc_gem[i]))
				owners[n++] = (struct omci_runtime_owner) {
					luna_svc_gem[i], 0, luna_svc_flow(i), 2
				};
			continue;
		}
		if (!luna_svc_owned[i] || !luna_svc_ready[i] || a < 0 ||
		    !luna_idle_owned[a] || !luna_idle_ready[a] ||
		    luna_svc_gem[i] == gpon_omcc_gem_port || luna_svc_gem[i] == GPON_MCAST_GEM)
			continue;
		owners[n++] = (struct omci_runtime_owner) {
			luna_svc_gem[i], luna_idle_alloc[a], luna_svc_flow(i),
			1 | (luna_packet_ds_owner(luna_svc_flow(i), luna_svc_gem[i]) ? 2 : 0)
		};
	}
	spin_lock_irqsave(&luna_rx_binding_lock, flags);
	if (luna_rx_valid[GPON_MCAST_FLOW])
		owners[n++] = (struct omci_runtime_owner) {
			luna_rx_gem[GPON_MCAST_FLOW], 0, GPON_MCAST_FLOW, 2
		};
	spin_unlock_irqrestore(&luna_rx_binding_lock, flags);
	spin_lock_irqsave(&luna_packet_lock, flags);
	if (!luna_packet_managed() || READ_ONCE(hg1_packet_uni) != luna_packet_requested_class ||
	    luna_packet_wire_candidate != luna_gpon_packet_wire_mode()) {
		omci_runtime_withdraw(&luna_packet_runtime);
		luna_packet_error = -EAGAIN;
	} else if (luna_packet_wire_candidate) {
		luna_packet_error = omci_runtime_publish_wire(&luna_packet_runtime, &luna_packet_candidate,
							     owners, n, &luna_packet_endpoints);
	} else {
		luna_packet_error = omci_runtime_publish(&luna_packet_runtime, &luna_packet_candidate,
						 owners, n, luna_packet_class, luna_packet_inst);
	}
	active = !luna_packet_error && omci_runtime_active(&luna_packet_runtime);
	spin_unlock_irqrestore(&luna_packet_lock, flags);
	return active;
}

bool luna_gpon_packet_prepare(const u8 *frame, unsigned int length, bool downstream,
			      u16 gem, struct omci_packet_decision *decision)
{
	unsigned long flags;
	bool ok = false;

	spin_lock_irqsave(&luna_packet_lock, flags);
	if (luna_packet_managed() && luna_gpon_data_ready())
		ok = omci_runtime_prepare(&luna_packet_runtime, frame, length, downstream, gem,
					  decision) == OMCI_POLICY_FORWARD;
	spin_unlock_irqrestore(&luna_packet_lock, flags);
	return ok;
}
EXPORT_SYMBOL(luna_gpon_packet_prepare);

bool luna_gpon_packet_validate(const struct omci_packet_decision *decision)
{
	unsigned long flags;
	bool ok;

	spin_lock_irqsave(&luna_packet_lock, flags);
	ok = luna_packet_managed() && luna_gpon_data_ready() &&
		omci_runtime_validate(&luna_packet_runtime, decision);
	spin_unlock_irqrestore(&luna_packet_lock, flags);
	return ok;
}
EXPORT_SYMBOL(luna_gpon_packet_validate);

/* Diagnostic source equality is checked under the same exclusion. Never label
 * a freshly compiled, different MIB as installed using an older owner map. */
static u8 luna_packet_route_state(const struct omci_service_policy *p, unsigned int route)
{
	unsigned long flags;
	u8 installed = 0;

	spin_lock_irqsave(&luna_packet_lock, flags);
	if (luna_packet_managed() && luna_gpon_data_ready() && route < p->routes &&
	    route < OMCI_POLICY_ROUTES && !memcmp(p, &luna_packet_runtime.policy, sizeof(*p)))
		installed = luna_packet_runtime.installed[route];
	spin_unlock_irqrestore(&luna_packet_lock, flags);
	return installed;
}
