'use strict';
'require view';
'require rpc';
'require poll';

var callOverview = rpc.declare({ object: 'hg1', method: 'overview', expect: { '': {} } });
var callWan = rpc.declare({ object: 'network.interface.wan', method: 'status', expect: { '': {} } });

function tag(vid, protocol) { return { vid: vid, protocol: protocol || '802.1Q' }; }
function tagStack(tags) {
    if (!tags.length) return E('span', { 'class': 'hg1-chip hg1-untagged' }, _('Untagged'));
    return E('div', { 'class': 'hg1-stack' }, tags.map(function(t, i) {
        return E('span', { 'class': 'hg1-chip' }, [
            E('b', {}, t.vid == null || t.vid === '' ? _('Any inner VID') : 'VLAN ' + t.vid),
            E('small', {}, (tags.length > 1 ? (i ? _('Inner') : _('Outer')) + ' · ' : '') + t.protocol)
        ]);
    }));
}
function ruleModel(rule) {
    var input = [], output, depth = Number(rule.depth);
    if (depth > 0) input.push(tag(rule.outer_vid, rule.outer_proto));
    if (depth > 1) input.push(tag(rule.inner_vid, rule.inner_proto));
    output = input.map(function(t) { return tag(t.vid, t.protocol); });
    var labels = {
        retag_outer: _('Change outer VID'), pop_outer: _('Remove outer tag'),
        pop_all: _('Remove both tags'),
        retag_inner: _('Change inner VID'), pop_retag_inner: _('Remove outer, change inner VID'),
        push_outer: _('Add outer tag'), push_qinq: _('Add two tags (QinQ)')
    };
    switch (rule.operation) {
    case 'retag_outer': if (output[0]) output[0].vid = rule.new_vid; break;
    case 'pop_outer': output.shift(); break;
    case 'pop_all': output = []; break;
    case 'retag_inner': if (output[1]) output[1].vid = rule.new_vid; break;
    case 'pop_retag_inner': output.shift(); if (output[0]) output[0].vid = rule.new_vid; break;
    case 'push_outer': output.unshift(tag(rule.new_vid, rule.new_proto || '802.1ad')); break;
    case 'push_qinq':
        output = [tag(rule.new_vid, rule.new_proto || '802.1ad'), tag(rule.new_inner_vid, rule.new_inner_proto || '802.1Q')];
        break;
    }
    return { input: input, output: output, action: labels[rule.operation] || _('Invalid operation') };
}
function rangesNode(ranges) {
    if (!Array.isArray(ranges)) return E('span', { 'class': 'hg1-muted' }, _('Unavailable'));
    if (!ranges.length) return E('span', { 'class': 'hg1-muted' }, _('None recorded'));
    return E('span', { 'class': 'hg1-range-list' }, ranges.map(function(r) {
        return E('span', { 'class': 'hg1-chip' }, r.first === r.last ? String(r.first) : r.first + '–' + r.last);
    }));
}
function card(label, value, detail, state) {
    return E('div', { 'class': 'hg1-card' }, [E('span', { 'class': 'hg1-muted' }, label),
        E('strong', { 'class': 'hg1-value ' + (state || '') }, value), E('small', {}, detail)]);
}
function node(symbol, title, detail, state) {
    return E('div', { 'class': 'hg1-node' }, [E('span', { 'class': 'hg1-symbol ' + (state || ''), 'aria-hidden': 'true' }, symbol),
        E('strong', {}, title), E('small', {}, detail)]);
}
function settingLink(path, label) { return E('a', { 'class': 'cbi-button cbi-button-neutral', href: L.url('admin', ...path.split('/')) }, label); }

function serviceModel(route, active) {
    var locked = !!(route.flags & 8), blocked = !!route.blocked;
    var installed = active ? (route.installed || 0) : 0;
    active = installed !== 0;
    var running = installed === route.direction ? _('Policy active') :
        installed === 1 ? _('Upstream active; downstream pending') : _('Downstream active; upstream pending');
    var programs = (route.programs || []).filter(function(index) { return index != null; }).length;
    var legacyPrograms = (route.legacy || []).filter(function(index) { return index != null; }).length;
    programs += legacyPrograms;
    return {
        interfaceName: route.uni_class === 329 ? _('VEIP') : _('Ethernet UNI'),
        direction: route.direction === 1 ? '←' : route.direction === 2 ? '→' : '↔',
        state: legacyPrograms && (route.blocked & 1) ? _('Conflicting VLAN operations') : blocked ? _('Operation not supported') : locked ? _('Locked by the OLT') : active ? running : _('Provisioned; policy not installed'),
        pending: blocked || locked || !active,
        allocation: route.alloc == null ? _('Allocation not assigned') : _('Allocation %s').format(route.alloc),
        action: programs ? _('VLAN policies: %s').format(programs) : _('No VLAN operation'),
        priority: route.mapper == null ? null : Array.from({ length: 8 }, function(_, i) { return i; })
            .filter(function(i) { return route.pbit_mask & (1 << i); }).join(', ')
    };
}

function servicePanel(info) {
    var children = [E('h3', {}, _('OLT service paths'))];
    if (!info || !info.available) {
        children.push(E('p', { 'class': 'hg1-empty' }, _('The OLT service model is unavailable.')));
        return E('section', { 'class': 'hg1-panel' }, children);
    }
    if (!info.compiled || info.error) {
        children.push(E('p', { 'class': 'hg1-warning' }, _('The service model could not be compiled completely (error %s). No partial path list is shown.').format(info.error)));
        return E('section', { 'class': 'hg1-panel' }, children);
    }
    children.push(E('p', { 'class': 'hg1-muted' },
        _('These paths come from OMCI relationships between GEM ports, bridges, priority mappers and Ethernet interfaces. Provisioning does not confirm hardware installation or live traffic.')));
    if (!info.routes.length) children.push(E('p', { 'class': 'hg1-empty' }, _('No complete service path is provisioned.')));
    info.routes.forEach(function(route, i) {
        var model = serviceModel(route, info.packet_engine_active);
        children.push(E('article', { 'class': 'hg1-rule hg1-colour-' + (i % 4) + (model.pending ? ' hg1-pending' : '') }, [
            E('div', { 'class': 'hg1-rule-heading' }, [E('strong', {}, _('Service path %s').format(i + 1)), E('span', { 'class': 'hg1-state' }, model.state)]),
            E('div', { 'class': 'hg1-flow' }, [
                E('div', { 'class': 'hg1-end' }, [E('span', { 'class': 'hg1-chip' }, 'GEM ' + route.gem), E('small', {}, model.allocation)]),
                E('div', { 'class': 'hg1-action' }, [E('span', { 'class': 'hg1-direction', 'aria-hidden': 'true' }, model.direction), E('b', {}, model.action)]),
                E('div', { 'class': 'hg1-end' }, E('span', { 'class': 'hg1-chip' }, model.interfaceName + ' ' + route.uni))
            ]),
            E('p', { 'class': 'hg1-rule-description' }, [
                route.bridge == null ? _('Direct connection') : _('Bridge %s').format(route.bridge),
                model.priority == null ? '' : ' · ' + _('Mapped priorities: %s').format(model.priority),
                route.flags & 16 ? ' · ' + _('Multicast service') : route.flags & 32 ? ' · ' + _('Broadcast service') : ''
            ])
        ]));
    });
    var g = info.graph;
    if (g.unresolved || g.unsupported || g.conflicts)
        children.push(E('p', { 'class': 'hg1-warning' }, _('Other relationships: %s unresolved, %s unsupported, %s conflicting.').format(g.unresolved, g.unsupported, g.conflicts)));
    return E('section', { 'class': 'hg1-panel' }, children);
}

function accelerationText(policy, saved) {
    var names = { off: _('no flow offload'), software: _('software flow offload'), hardware: _('hardware flow offload') };
    var requested = policy.acceleration_requested;
    var details = [];
    if (Object.prototype.hasOwnProperty.call(names, requested))
        details.push(_('The applied policy requested %s.').format(names[requested]));
    if (Object.prototype.hasOwnProperty.call(names, saved) && saved !== requested)
        details.push(_('The saved configuration requests %s.').format(names[saved]));

    if (policy.hardware_offload === 1)
        details.push(_('The firewall allows hardware flow offload. ASIC traffic has not been verified.'));
    else if (policy.software_offload === 1)
        details.push(_('The firewall enables software flow offload.'));
    else if (policy.software_offload === 0 && policy.hardware_offload === 0)
        details.push(_('Flow offload is disabled in the firewall.'));

    var reasons = {
        mode: _('Flow offload applies in router mode.'),
        translation: _('VLAN translation requires CPU forwarding.'),
        bridge: _('One or more service VLANs bridge directly to Ethernet.'),
        endpoint: _('Both OMCI interfaces are selected for routed services.'),
        omci: _('Automatic OMCI rules keep routed traffic in software.'),
        wan: _('This WAN protocol or VLAN stack requires software forwarding.'),
        gem: _('The driver cannot verify the incoming GPON service before hardware routing.'),
        driver: _('The installed Ethernet driver does not expose hardware routing controls.')
    };
    if (Object.prototype.hasOwnProperty.call(reasons, policy.hardware_fallback))
        details.push(reasons[policy.hardware_fallback]);
    else if (policy.translation_rules > 0 && policy.software_offload === 0)
        details.push(reasons.translation);
    return details.join(' ');
}

function snapshot(data) {
    var st = data[0] || {}, wan = data[1] || {}, h = st.health || {}, eth = st.ethernet || {}, o = st.optical || {};
    var translation = st.translation || {}, rules = translation.rules || [], vlans = st.vlans || {}, policy = st.policy || {};
    var passthrough = st.mode === 'passthrough', registered = h.onu_state === 5 && h.los === 0;
    var mode = passthrough ? _('VLAN passthrough') : st.mode === 'half_bridge' ? _('PPPoE half bridge') :
        st.mode === 'router' ? _('Router') : _('Unknown');
    var gpon = h.onu_state == null ? _('Unavailable') : 'O' + h.onu_state;
    var signal = h.los == null || h.los < 0 ? _('Signal state unknown') : h.los ? _('Loss of optical signal') : _('Optical signal detected');
    var applied = translation.valid && translation.installed;
    var wanKnown = typeof wan.up === 'boolean';
    var session = passthrough ? _('The Ethernet router handles the connection.') :
        ['pppoe', 'pppoe_half'].includes(st.wan?.protocol) ? _('PPPoE') : _('Connection state from the system');
    if (st.mode === 'half_bridge') {
        var half = st.half_bridge || {};
        session = half.state === 'active' && half.address ? _('IPv4 address shared with Ethernet: %s').format(half.address) :
            half.state === 'error' ? _('IPv4 address sharing failed') : _('Waiting to share an IPv4 address');
    }
    var cards = E('div', { 'class': 'hg1-cards' }, [
        card(_('GPON registration'), gpon, signal, registered ? 'hg1-good' : h.los === 1 ? 'hg1-warning' : ''),
        card(_('WAN session'), passthrough ? _('Passthrough') : wanKnown ? (wan.up ? _('Connected') : _('Disconnected')) : _('Unavailable'),
            session, !passthrough && wan.up ? 'hg1-good' : ''),
        card(_('Receive optical power'), o.rx_dbm == null ? _('Unavailable') : Number(o.rx_dbm).toFixed(2) + ' dBm',
            o.rx_dbm == null ? _('No fresh optical measurement') : _('Cached reading, at most 15 seconds old'))
    ]);
    var topology = E('div', { 'class': 'hg1-topology', 'aria-label': _('Connection from GPON through this device to Ethernet') }, [
        node('PON', _('GPON network'), registered ? _('Registered · O5') : signal, registered ? 'hg1-good' : ''),
        E('span', { 'class': 'hg1-wire', 'aria-hidden': 'true' }, _('Fibre')),
        node('ONT', _('This device'), mode),
        E('span', { 'class': 'hg1-wire', 'aria-hidden': 'true' }, _('Cable')),
        node('LAN', _('Ethernet'), eth.carrier === true ? (eth.speed ? eth.speed + ' Mbit/s' : _('Link detected')) : eth.carrier === false ? _('No link') : _('Link state unknown'), eth.carrier === true ? 'hg1-good' : '')
    ]);
    var policyText = policy.mode === st.mode ? _('Last applied mode: %s.').format(mode) : _('The selected mode has not been confirmed as applied.');
    var acceleration = st.mode === 'half_bridge'
        ? (st.half_bridge_download_requested
            ? _('Software flow offload is requested for established IPv4 TCP downloads to the selected client.')
            : _('Standard IP forwarding is selected for the half bridge.'))
        : accelerationText(policy, st.acceleration_requested);
    if (acceleration) policyText += ' ' + acceleration;
    var rows = rules.map(function(rule, i) {
        var model = ruleModel(rule), upstream = rule.direction === 'upstream', disabled = rule.enabled === '0';
        var state = disabled ? _('Disabled') : !translation.valid ? _('Configuration needs correction') : applied ? _('Last applied') : _('Pending application');
        var explanation = upstream ? _('Local network to GPON') : _('GPON to local network');
        explanation += rule.operation === 'push_outer' ? ' · ' + _('New outer PCP %s, DEI 0.').format(rule.new_priority || '0') : ' · ' + _('Retained tags keep their PCP and DEI.');
        return E('article', { 'class': 'hg1-rule hg1-colour-' + (i % 4) + (disabled || !applied ? ' hg1-pending' : ''), 'data-direction': upstream ? 'upstream' : 'downstream' }, [
            E('div', { 'class': 'hg1-rule-heading' }, [E('strong', {}, _('Rule %s').format(i + 1)), E('span', { 'class': 'hg1-state' }, state)]),
            E('div', { 'class': 'hg1-flow' }, [
                E('div', { 'class': 'hg1-end' }, tagStack(upstream ? model.output : model.input)),
                E('div', { 'class': 'hg1-action' }, [E('span', { 'class': 'hg1-direction', 'aria-hidden': 'true' }, upstream ? '←' : '→'), E('b', {}, model.action)]),
                E('div', { 'class': 'hg1-end' }, tagStack(upstream ? model.input : model.output))
            ]), E('p', { 'class': 'hg1-rule-description' }, explanation)
        ]);
    });
    if (!rows.length) rows.push(E('p', { 'class': 'hg1-empty' }, passthrough ?
        _('All delivered service VLANs pass through without local translation, including stacked VLANs.') :
        _('No VLAN translation rules are configured. The WAN interface selects the local service VLAN.')));
    var services = E('section', { 'class': 'hg1-panel' }, [
        E('h3', {}, _('VLAN paths')), E('p', { 'class': 'hg1-muted' }, _('Read each row in the direction of its arrow. Rules are evaluated in order; the first match in each direction wins.')),
        E('div', { 'class': 'hg1-flow hg1-column-labels' }, [E('strong', {}, _('GPON side')), E('strong', {}, _('VLAN handling')), E('strong', {}, _('Local side'))]),
        E('div', { 'class': 'hg1-rules' }, rows),
        E('p', { 'class': 'hg1-legend' }, _('Solid lines mean the configuration matches the last successful rule application. Dashed lines mean disabled or pending rules. Neither line style confirms live traffic. Unmatched frames keep their tags.'))
    ]);
    var census = E('section', { 'class': 'hg1-panel' }, [E('h3', {}, _('VLAN evidence')), E('p', { 'class': 'hg1-muted' },
        _('The GPON driver reports provisioned outer VLANs and VLANs seen since boot. These are not per-service traffic counters. OLT associations are shown separately in the service paths.')),
        E('dl', { 'class': 'hg1-census' }, [
            E('dt', {}, _('Provisioned by OMCI')), E('dd', {}, rangesNode(vlans.provisioned)),
            E('dt', {}, _('Received from GPON')), E('dd', {}, rangesNode(vlans.rx)),
            E('dt', {}, _('Sent to GPON')), E('dd', {}, rangesNode(vlans.tx))
        ])
    ]);
    var runtime = st.runtime || {};
    var opticalRestartAvailable = runtime.restart_allowed === 1 ||
        (runtime.restart_allowed === 0 && runtime.running === 1 && runtime.error === 0);
    var storageWarning = st.persistent === false ? E('p', { 'class': 'alert-message warning', role: 'alert' },
        _('Configuration changes may be lost on restart. Check configuration storage before saving.')) :
        st.persistent === null ? E('p', { 'class': 'alert-message warning', role: 'alert' },
            _('Configuration storage status is unavailable.')) : '';
    return E('div', {}, [storageWarning, cards, E('section', { 'class': 'hg1-panel' }, [E('h3', {}, _('Connection')), topology,
        E('p', { 'class': 'hg1-muted' }, policyText), E('p', { 'class': 'hg1-muted' }, _('GPON registration and a WAN session are separate states. Internet reachability is not tested here.'))]), services, servicePanel(st.services), census,
        st.optical_pending ? E('p', { 'class': 'alert-message warning' },
            opticalRestartAvailable ? _('Saved optical changes apply when the optical service starts again.') :
            _('Saved optical changes require a reboot.')) : '']);
}
function readOverview() { return Promise.all([callOverview(), callWan().catch(function() { return {}; })]); }

return view.extend({
    load: readOverview,
    render: function(data) {
        var content = E('div', {}, snapshot(data)), feedback = E('p', { 'class': 'hg1-muted', 'role': 'status' }, _('Refreshes every 20 seconds.'));
        poll.add(function() {
            return readOverview().then(function(next) {
                content.replaceChildren(snapshot(next)); feedback.textContent = _('Refreshes every 20 seconds.');
            }).catch(function() { feedback.textContent = _('Refresh failed. Displayed information may be out of date.'); });
        }, 20);
        return E('div', { 'class': 'hg1-overview' }, [
            E('link', { 'rel': 'stylesheet', 'href': L.resource('view/hg1/overview.css') }),
            E('div', { 'class': 'hg1-title' }, [E('div', {}, [E('h2', {}, _('Connection overview')), E('p', { 'class': 'hg1-muted' }, _('Connection state and VLAN handling at a glance.'))]),
                E('div', { 'class': 'hg1-links' }, [settingLink('network/network', _('Interfaces')), settingLink('gpon/optics', _('Identity and optics')), settingLink('gpon/vlan', _('VLAN forwarding'))])]),
            content, feedback
        ]);
    },
    handleSaveApply: null,
    handleSave: null,
    handleReset: null
});
