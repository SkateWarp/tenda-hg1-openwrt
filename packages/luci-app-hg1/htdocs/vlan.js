'use strict';
'require view';
'require form';
'require uci';
'require rpc';

var callStatus = rpc.declare({ object: 'hg1', method: 'status', expect: { '': {} } });

function forwardingOptions(map, status) {
    var s = map.section(form.NamedSection, 'main', 'datapath');
    var proto = uci.get('network', 'wan', 'proto');
    var half = proto === 'pppoe_half' || uci.get('hg1', 'main', 'mode') === 'half_bridge';
    var o = s.option(form.ListValue, 'mode', _('Forwarding mode'));
    o.value('router', _('Local services'));
    o.value('passthrough', _('Full VLAN passthrough'));
    o.rmempty = false;
    o.cfgvalue = function(section) {
        return uci.get('hg1', section, 'mode') === 'passthrough' ? 'passthrough' : 'router';
    };
    o.description = _('Local services use the WAN interface. Full passthrough carries the received VLAN trunk to Ethernet.');

    if (!half) {
        o = s.option(form.DynamicList, 'bridge_vlan', _('Direct bridge VLANs'));
        o.depends('mode', 'router');
        o.retain = true;
        o.datatype = 'range(1,4094)';
        o.description = _('Enter the outer VLAN seen on Ethernet after downstream VLAN treatment. Selected services bridge directly in both directions.');
        o.validate = function(section, value) {
            var device = uci.get('network', 'wan', 'device') || '';
            var tag = device.match(/^gpon0\.([0-9]+)(?:\.|$)/);
            var active = [];
            if (proto !== 'none' && tag)
                active.push(Number(tag[1]));
            if (uci.get('hg1_services', 'voice', 'enabled') === '1')
                active.push(Number(uci.get('hg1_services', 'voice', 'vid')));
            if (status.iptv?.installed && status.iptv.conflict == null &&
                uci.get('hg1_services', 'iptv', 'enabled') === '1') {
                active.push(Number(uci.get('hg1_services', 'iptv', 'membership_vid')));
                active.push(Number(uci.get('hg1_services', 'iptv', 'data_vid')));
            }
            return !active.includes(Number(value)) || _('This VLAN is assigned to a routed service.');
        };
    }

    o = s.option(form.ListValue, 'omci_policy', _('Operator VLAN rules'));
    o.value('auto', _('Apply the OLT configuration'));
    o.value('manual', _('Keep the GPON tags for local configuration'));
    o.default = 'auto';
    o.rmempty = false;
    o.retain = true;
    o.depends('mode', 'router');

    function endpoint(field, dependencies) {
        var option = s.option(form.ListValue, field, _('OMCI service endpoint'));
        option.value('0', _('Automatic'));
        option.value('329', _('VEIP'));
        option.value('11', _('Ethernet UNI (PPTP)'));
        option.value('65535', _('VEIP and Ethernet UNI'));
        option.default = '0';
        option.rmempty = false;
        option.retain = true;
        option.depends(dependencies);
        option.description = _('Automatic prefers VEIP and falls back to Ethernet UNI. Select both endpoints when the operator provisions separate services on each.');
        return option;
    }
    endpoint('omci_endpoint', { mode: 'router', omci_policy: 'auto' });
    o = endpoint('passthrough_endpoint', { mode: 'passthrough' });
    o.cfgvalue = function(section) {
        return uci.get('hg1', section, 'passthrough_endpoint') ||
            uci.get('hg1', section, 'omci_endpoint') || '0';
    };

    o = s.option(form.Value, '_service_vlan', _('GPON service VLAN (OMCI)'));
    o.uciconfig = 'gpon';
    o.ucisection = 'identity';
    o.ucioption = 'service_vlan';
    o.datatype = 'range(0,4094)';
    o.placeholder = _('Automatic from WAN device');
    o.retain = true;
    o.depends('hg1.main.mode', 'router');
    o.description = _('Selects a data GEM using the OLT’s VLAN rules (MEs 84 and 171). Use the provider-facing outer VID when translating tags. Enter 0 for the default GEM.');

    if (!half && proto !== 'pppoe') {
        o = s.option(form.ListValue, 'ipv6', _('Routed IPv6'));
        o.value('auto', _('Automatic'));
        o.value('0', _('Disabled'));
        o.depends('mode', 'router');
        o.retain = true;
        o.rmempty = false;
    }

    if (!half) {
        o = s.option(form.ListValue, 'acceleration', _('Forwarding acceleration'));
        o.value('off', _('Disabled'));
        o.value('software', _('Software flow offload'));
        o.value('hardware', _('Hardware L34 offload (experimental)'));
        o.depends('mode', 'router');
        o.retain = true;
        o.rmempty = false;
        o.description = _('Direct bridge VLANs and automatic OMCI rules restrict hardware offload. Enabled translation rules disable both forms of offload.');
    }
}

return view.extend({
    load: function() {
        return Promise.all([uci.load('hg1'), uci.load('gpon'), uci.load('network'),
            uci.load('hg1_services').catch(function() {}), callStatus()]);
    },
    render: function(data) {
        var m = new form.Map('hg1', _('VLAN forwarding'));
        m.chain('gpon');
        forwardingOptions(m, data[4]);
        var s = m.section(form.GridSection, 'vlan_rule', _('Translation rules'),
            _('The first matching rule in each direction applies. Unmatched frames keep their tags. Configure the return direction separately.'));
        s.anonymous = true; s.addremove = true; s.sortable = true; s.nodescriptions = true;
        var o = s.option(form.Flag, 'enabled', _('Enabled')); o.default = '1'; o.rmempty = false;
        o = s.option(form.ListValue, 'direction', _('Direction'));
        o.value('downstream', _('GPON to local network')); o.value('upstream', _('Local network to GPON')); o.default = 'downstream'; o.rmempty = false;
        o = s.option(form.ListValue, 'destination', _('Destination'));
        o.value('any', _('Any Ethernet destination'));
        o.value('ipv4_multicast', _('IPv4 multicast MAC'));
        o.value('ipv6_multicast', _('IPv6 multicast MAC'));
        o.default = 'any'; o.rmempty = false;
        o.description = _('Match a multicast destination before translating the VLAN. Add an upstream rule for group reports that need the original service VLAN.');
        o = s.option(form.ListValue, 'depth', _('Received tags'));
        o.value('0', _('Untagged')); o.value('1', _('One VLAN')); o.value('2', _('Two VLANs (QinQ)')); o.default = '1'; o.rmempty = false;
        function tag(field, label, def) {
            var v = s.option(form.ListValue, field, label);
            v.value('802.1Q', '802.1Q (0x8100)'); v.value('802.1ad', '802.1ad (0x88a8)');
            v.modalonly = true; v.default = def; v.rmempty = false; v.retain = true; return v;
        }
        o = tag('outer_proto', _('Outer tag protocol'), '802.1Q'); o.depends('depth', '1'); o.depends('depth', '2');
        o = s.option(form.Value, 'outer_vid', _('Received outer VID')); o.datatype = 'range(0,4094)'; o.rmempty = false; o.retain = true;
        o.depends('depth','1'); o.depends('depth','2');
        o = tag('inner_proto', _('Inner tag protocol'), '802.1Q'); o.depends('depth','2');
        o = s.option(form.Value, 'inner_vid', _('Received inner VID')); o.datatype = 'range(0,4094)'; o.placeholder = _('Any'); o.depends('depth','2'); o.retain = true;
        o = s.option(form.ListValue, 'operation', _('Operation')); o.default = 'retag_outer'; o.rmempty = false;
        o.value('retag_outer', _('Change outer VID'));
        o.value('pop_outer', _('Remove outer tag'));
        o.value('pop_all', _('Remove both tags'));
        o.value('retag_inner', _('Change inner VID, keep outer tag'));
        o.value('pop_retag_inner', _('Remove outer tag and change inner VID'));
        o.value('push_outer', _('Add an outer tag'));
        o.value('push_qinq', _('Add two tags (QinQ)'));
        o.validate = function(section, value) {
            var depth = this.map.lookupOption('depth', section)[0].formvalue(section);
            if ((depth === '0' && !['push_outer', 'push_qinq'].includes(value)) ||
                (depth === '2' && value === 'push_outer') || (depth !== '0' && value === 'push_qinq') ||
                (depth !== '2' && ['pop_all', 'retag_inner', 'pop_retag_inner'].includes(value)))
                return _('Select an operation compatible with the received tag count.');
            return true;
        };
        o = s.option(form.Value, 'new_vid', _('New VID')); o.datatype = 'range(0,4094)'; o.rmempty = false; o.retain = true;
        ['retag_outer','retag_inner','pop_retag_inner','push_outer','push_qinq'].forEach(function(v) { o.depends('operation',v); });
        o = tag('new_proto', _('New outer protocol'), '802.1ad'); o.depends('operation','push_outer'); o.depends('operation','push_qinq');
        o = s.option(form.ListValue, 'new_priority', _('New outer priority')); o.default = '0'; o.rmempty = false; o.retain = true;
        for (var i=0; i<8; i++) o.value(String(i),String(i)); o.depends('operation','push_outer'); o.depends('operation','push_qinq');
        o.modalonly = true;
        o.description = _('Existing tags keep PCP and DEI when their VID changes. A newly added tag uses this PCP and DEI 0. A removed outer tag cannot be recovered automatically.');
        o = tag('new_inner_proto', _('New inner protocol'), '802.1Q'); o.depends('operation','push_qinq');
        o = s.option(form.Value, 'new_inner_vid', _('New inner VID'));
        o.modalonly = true; o.datatype = 'range(0,4094)'; o.rmempty = false; o.retain = true;
        o.depends('operation','push_qinq');
        o = s.option(form.ListValue, 'new_inner_priority', _('New inner priority'));
        o.modalonly = true; o.default = '0'; o.rmempty = false; o.retain = true;
        for (var p=0; p<8; p++) o.value(String(p),String(p));
        o.depends('operation','push_qinq');
        s.children.forEach(function(field) {
            if (['direction','destination','depth','operation'].indexOf(field.option) >= 0)
                field.textvalue = function(section) { var value = this.cfgvalue(section), index = this.keylist.indexOf(value); return index >= 0 ? this.vallist[index] : value; };
        });
        return m.render().then(function(node) {
            return E('div', {}, [E('p', {}, E('a', { href: L.url('admin', 'network', 'network') },
                _('Configure the WAN protocol and device in Network → Interfaces'))), node]);
        });
    }
});
