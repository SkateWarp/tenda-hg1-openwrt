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
        var hasSipProxy = data[2].sip_proxy_installed;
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
        if (hasSipProxy) {
            var handling = voice.option(form.ListValue, 'sip_mode', _('Voice handling'));
            handling.value('route', _('Route voice traffic'));
            handling.value('proxy', _('SIP proxy'));
            handling.default = 'route';
            handling.depends('enabled', '1');
            handling.retain = true;
            handling.rmempty = false;

            function sipField(name, title, datatype, initial) {
                var field = voice.option(form.Value, name, title);
                field.depends({ enabled: '1', sip_mode: 'proxy' });
                field.datatype = datatype;
                field.placeholder = initial;
                field.retain = true;
                return field;
            }

            sipField('sip_client', _('SIP client IPv4 address'), 'ip4addr').rmempty = false;
            sipField('sip_server', _('Registrar IPv4 address'), 'ip4addr').rmempty = false;
            sipField('sip_server_port', _('Registrar UDP port'), 'range(1,65535)', '5060');
            sipField('sip_listen_port', _('Local SIP UDP port'), 'range(1024,65535)', '5060');
            var media = sipField('sip_media', _('RTP media network'), 'cidr4');
            media.description = _('Leave empty to accept media from the registrar’s IPv4 address.');
            sipField('sip_rtp_min', _('First RTP port'), 'range(1024,65534)', '16384');
            sipField('sip_rtp_max', _('Last RTP port'), 'range(1025,65535)', '16447');
        }

        var destinations = voice.option(form.DynamicList, 'route', _('Voice destinations'),
            _('Use IPv4 networks or a /32 for a single server. The SIP proxy adds its registrar and media network.'));
        destinations.datatype = 'cidr4';
        destinations.depends('enabled', '1');
        destinations.rmempty = true;
        destinations.validate = function(section, value) {
            if (!L.toArray(value).filter(Boolean).length &&
                (!hasSipProxy || handling.formvalue(section) !== 'proxy'))
                return _('Enter at least one voice destination.');
            return true;
        };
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
