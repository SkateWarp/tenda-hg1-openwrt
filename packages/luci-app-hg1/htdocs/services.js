'use strict';
'require view';
'require form';
'require uci';
'require rpc';

var callStatus = rpc.declare({ object: 'hg1', method: 'status', expect: { '': {} } });

return view.extend({
    load: function() {
        return Promise.all([uci.load('hg1_services'), uci.load('hg1'), callStatus()]);
    },

    render: function(data) {
        var iptvStatus = data[2].iptv || {};
        var map = new form.Map('hg1_services', _('Routed services'),
            _('Connect voice and IPTV services alongside the Internet connection in router mode.'));

        function service(id, title) {
            var section = map.section(form.NamedSection, id, 'service', title);
            var enabled = section.option(form.Flag, 'enabled', _('Enable service'));
            enabled.rmempty = false;
            return section;
        }

        function vlan(section, field, title, description) {
            var option = section.option(form.Value, field, title, description);
            option.depends('enabled', '1');
            option.datatype = 'range(1,4094)';
            option.validate = function(section, value) {
                var direct = L.toArray(uci.get('hg1', 'main', 'bridge_vlan')).map(Number);
                return !direct.includes(Number(value)) || _('This VLAN is listed under Direct bridge VLANs.');
            };
            option.rmempty = false;
            option.retain = true;
            return option;
        }

        function addresses(section) {
            var protocol = section.option(form.ListValue, 'proto', _('Address method'));
            protocol.value('dhcp', _('DHCP'));
            protocol.value('static', _('Static IPv4'));
            protocol.default = 'dhcp';
            protocol.depends('enabled', '1');
            protocol.retain = true;
            protocol.rmempty = false;
            var address = section.option(form.Value, 'address', _('IPv4 address and prefix'));
            address.datatype = 'cidr4';
            address.depends({ enabled: '1', proto: 'static' });
            address.rmempty = false;
            address.retain = true;
            var gateway = section.option(form.Value, 'gateway', _('IPv4 gateway'));
            gateway.datatype = 'ip4addr(nomask)';
            gateway.depends({ enabled: '1', proto: 'static' });
            gateway.retain = true;
        }

        var voice = service('voice', _('Voice'));
        vlan(voice, 'vid', _('Voice VLAN'), _('Local VLAN for the voice service after operator VLAN treatment.'));
        addresses(voice);
        var destinations = voice.option(form.DynamicList, 'route', _('Voice destinations'),
            _('Enter the operator’s IPv4 networks or a /32 for an individual server.'));
        destinations.datatype = 'cidr4';
        destinations.depends('enabled', '1');
        destinations.rmempty = false;
        destinations.retain = true;
        var nat = voice.option(form.Flag, 'masq', _('Masquerade voice traffic'));
        nat.default = '1';
        nat.depends('enabled', '1');
        nat.retain = true;
        nat.rmempty = false;

        if (iptvStatus.installed) {
            var iptv = service('iptv', _('IPTV'));
            vlan(iptv, 'membership_vid', _('IGMP membership VLAN'),
                _('The service obtains its IPv4 address here and sends membership reports through this VLAN.'));
            var dataVlan = vlan(iptv, 'data_vid', _('Multicast data VLAN'),
                _('Leave empty when streams and membership share a VLAN.'));
            dataVlan.rmempty = true;
            addresses(iptv);
        }

        return map.render().then(function(node) {
            var notices = [];
            if (uci.get('hg1', 'main', 'mode') !== 'router')
                notices.push(E('p', { 'class': 'alert-message warning' },
                    _('Routed services are used when the operating mode is Router.')));
            if (!iptvStatus.installed)
                notices.push(E('p', { 'class': 'alert-message' },
                    _('Install the IPTV package from System → Software to configure multicast routing.')));
            else if (iptvStatus.conflict != null)
                notices.push(E('p', { 'class': 'alert-message warning' },
                    _('IPTV is inactive because VLAN %s is assigned to another service. Choose an available VLAN.').format(iptvStatus.conflict)));
            return E('div', {}, notices.concat(node));
        });
    }
});
