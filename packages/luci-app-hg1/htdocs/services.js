'use strict';
'require view';
'require form';
'require uci';
'require rpc';
'require view.hg1.vlanownership as vlanOwnership';

var callStatus = rpc.declare({ object: 'hg1', method: 'status', expect: { '': {} } });

return view.extend({
    load: function() {
        return Promise.all([uci.load('hg1_services'), uci.load('hg1'), callStatus(), vlanOwnership.load()]);
    },

    render: function(data) {
        var iptvStatus = data[2].iptv || {};
        var hasSipProxy = data[2].sip_proxy_installed;
        var hasSipNat = data[2].sip_nat_installed;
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
                var owner = data[3].service_owners?.[section]?.[Number(value)];
                if (value && owner)
                    return _('This VLAN is assigned to network interface %s.').format(owner);
                if (!data[3].service_owners && value && data[3].wan_service_vlans[section] === Number(value))
                    return _('This VLAN is assigned to the Internet interface.');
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
        var savedMode = uci.get('hg1_services', 'voice', 'sip_mode');
        var showProxy = hasSipProxy || savedMode === 'proxy';
        var showNat = hasSipNat || savedMode === 'nat';
        if (showProxy || showNat) {
            var handling = voice.option(form.ListValue, 'sip_mode', _('Voice handling'));
            handling.value('route', _('Route voice traffic'));
            if (showProxy)
                handling.value('proxy', hasSipProxy ? _('SIP proxy') : _('SIP proxy (package required)'));
            if (showNat)
                handling.value('nat', hasSipNat ? _('SIP NAT') : _('SIP NAT (package required)'));
            handling.default = 'route';
            handling.depends('enabled', '1');
            handling.retain = true;
            handling.rmempty = false;

            function sipField(name, title, datatype, initial, mode) {
                var field = voice.option(form.Value, name, title);
                if (showProxy && mode !== 'nat')
                    field.depends({ enabled: '1', sip_mode: 'proxy' });
                if (showNat && mode !== 'proxy')
                    field.depends({ enabled: '1', sip_mode: 'nat' });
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
            if (showProxy) {
                sipField('sip_rtp_min', _('First RTP port'), 'range(1024,65534)', '16384', 'proxy');
                sipField('sip_rtp_max', _('Last RTP port'), 'range(1025,65535)', '16447', 'proxy');
            }
            if (showNat) {
                var endpoint = sipField('sip_nat_address', _('LAN SIP address'), 'ip4addr',
                    _('First LAN IPv4 address'), 'nat');
                endpoint.description = _('Set the LAN address that receives the client’s SIP packets.');
            }
        }

        var destinations = voice.option(form.DynamicList, 'route', _('Voice destinations'),
            _('Use IPv4 networks or a /32 for a single server. SIP modes add the registrar and media network.'));
        destinations.datatype = 'cidr4';
        destinations.depends('enabled', '1');
        destinations.rmempty = true;
        destinations.validate = function(section, value) {
            var mode = handling?.formvalue(section) || savedMode || 'route';
            if (!L.toArray(value).filter(Boolean).length && mode === 'route')
                return _('Enter at least one voice destination.');
            return true;
        };
        destinations.retain = true;
        var nat = voice.option(form.Flag, 'masq', _('Masquerade voice traffic'));
        nat.default = '1';
        if (showNat) {
            nat.depends({ enabled: '1', sip_mode: 'route' });
            nat.depends({ enabled: '1', sip_mode: 'proxy' });
        } else {
            nat.depends('enabled', '1');
        }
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
            if (data[2].mode !== 'router')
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
