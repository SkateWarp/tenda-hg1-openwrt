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
        retag_inner: _('Change inner VID'), pop_retag_inner: _('Remove outer, change inner VID'),
        push_outer: _('Add outer tag')
    };
    switch (rule.operation) {
    case 'retag_outer': if (output[0]) output[0].vid = rule.new_vid; break;
    case 'pop_outer': output.shift(); break;
    case 'retag_inner': if (output[1]) output[1].vid = rule.new_vid; break;
    case 'pop_retag_inner': output.shift(); if (output[0]) output[0].vid = rule.new_vid; break;
    case 'push_outer': output.unshift(tag(rule.new_vid, rule.new_proto || '802.1ad')); break;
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
function settingLink(path, label) { return E('a', { 'class': 'cbi-button cbi-button-neutral', href: L.url('admin', 'network', path) }, label); }

function snapshot(data) {
    var st = data[0] || {}, wan = data[1] || {}, h = st.health || {}, eth = st.ethernet || {}, o = st.optical || {};
    var translation = st.translation || {}, rules = translation.rules || [], vlans = st.vlans || {}, policy = st.policy || {};
    var passthrough = st.mode === 'passthrough', registered = h.onu_state === 5 && h.los === 0;
    var mode = passthrough ? _('VLAN passthrough') : st.mode === 'router' ? _('Router') : _('Unknown');
    var gpon = h.onu_state == null ? _('Unavailable') : 'O' + h.onu_state;
    var signal = h.los == null || h.los < 0 ? _('Signal state unknown') : h.los ? _('Loss of optical signal') : _('Optical signal detected');
    var enabled = rules.filter(function(r) { return r.enabled !== '0'; }).length;
    var applied = translation.valid && translation.installed;
    var wanKnown = typeof wan.up === 'boolean';
    var cards = E('div', { 'class': 'hg1-cards' }, [
        card(_('GPON registration'), gpon, signal, registered ? 'hg1-good' : h.los === 1 ? 'hg1-warning' : ''),
        card(_('WAN session'), passthrough ? _('Passthrough') : wanKnown ? (wan.up ? _('Connected') : _('Disconnected')) : _('Unavailable'),
            passthrough ? _('The Ethernet router handles the connection.') : (st.wan || {}).protocol === 'pppoe' ? _('PPPoE · connection state from the system') : _('Connection state from the system'), !passthrough && wan.up ? 'hg1-good' : ''),
        card(_('Receive optical power'), o.rx_dbm == null ? _('Unavailable') : Number(o.rx_dbm).toFixed(2) + ' dBm',
            o.rx_dbm == null ? _('No fresh optical measurement') : _('Cached reading, at most 15 seconds old')),
        card(_('Configuration storage'), st.persistent ? _('Persistent') : _('Temporary / unavailable'),
            st.persistent ? _('Writable JFFS2 overlay mounted') : _('Persistent storage is not confirmed'), st.persistent ? 'hg1-good' : 'hg1-warning')
    ]);
    var topology = E('div', { 'class': 'hg1-topology', 'aria-label': _('Connection from GPON through HG1 to Ethernet') }, [
        node('PON', _('GPON network'), registered ? _('Registered · O5') : signal, registered ? 'hg1-good' : ''),
        E('span', { 'class': 'hg1-wire', 'aria-hidden': 'true' }, _('Fibre')),
        node('HG1', _('Tenda HG1'), mode),
        E('span', { 'class': 'hg1-wire', 'aria-hidden': 'true' }, _('Cable')),
        node('LAN', _('Ethernet'), eth.carrier === true ? (eth.speed ? eth.speed + ' Mbit/s' : _('Link detected')) : eth.carrier === false ? _('No link') : _('Link state unknown'), eth.carrier === true ? 'hg1-good' : '')
    ]);
    var policyText = policy.mode === st.mode ? _('Last applied mode: %s.').format(mode) : _('The selected mode has not been confirmed as applied.');
    if (enabled) policyText += ' ' + _('Translation uses the CPU; flow offload is disabled when these rules are applied.');
    else if (policy.hardware_offload === 1) policyText += ' ' + _('Hardware flow offload was requested; physical acceleration is not yet qualified.');
    else if (policy.software_offload === 1) policyText += ' ' + _('Software flow offload was requested.');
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
        E('div', { 'class': 'hg1-flow hg1-column-labels' }, [E('strong', {}, _('GPON side')), E('strong', {}, _('HG1 action')), E('strong', {}, _('Local side'))]),
        E('div', { 'class': 'hg1-rules' }, rows),
        E('p', { 'class': 'hg1-legend' }, _('Solid lines mean the configuration matches the last successful rule application. Dashed lines mean disabled or pending rules. Neither line style confirms live traffic. Unmatched frames keep their tags.'))
    ]);
    var census = E('section', { 'class': 'hg1-panel' }, [E('h3', {}, _('VLAN evidence')), E('p', { 'class': 'hg1-muted' },
        _('The GPON driver reports provisioned outer VLANs and VLANs seen since boot. These are not per-service traffic counters. GEM and VEIP/PPTP associations are not available in this view.')),
        E('dl', { 'class': 'hg1-census' }, [
            E('dt', {}, _('Provisioned by OMCI')), E('dd', {}, rangesNode(vlans.provisioned)),
            E('dt', {}, _('Received from GPON')), E('dd', {}, rangesNode(vlans.rx)),
            E('dt', {}, _('Sent to GPON')), E('dd', {}, rangesNode(vlans.tx))
        ])
    ]);
    return E('div', {}, [cards, E('section', { 'class': 'hg1-panel' }, [E('h3', {}, _('Connection')), topology,
        E('p', { 'class': 'hg1-muted' }, policyText), E('p', { 'class': 'hg1-muted' }, _('GPON registration and a WAN session are separate states. Internet reachability is not tested here.'))]), services, census,
        st.optical_pending ? E('p', { 'class': 'alert-message warning' }, _('Saved optical changes require a reboot.')) : '']);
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
            E('div', { 'class': 'hg1-title' }, [E('div', {}, [E('h2', {}, _('HG1 overview')), E('p', { 'class': 'hg1-muted' }, _('Connection state and VLAN handling at a glance.'))]),
                E('div', { 'class': 'hg1-links' }, [settingLink('hg1', _('Network settings')), settingLink('hg1_optics', _('GPON and optics')), settingLink('hg1_vlan', _('Edit VLAN rules'))])]),
            content, feedback
        ]);
    },
    handleSaveApply: null,
    handleSave: null,
    handleReset: null
});
