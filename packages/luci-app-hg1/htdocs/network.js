'use strict';
'require view';
'require form';
'require uci';
'require rpc';

var callStatus = rpc.declare({ object: 'hg1', method: 'status', expect: { '': {} } });

return view.extend({
    load: function() { return Promise.all([
        uci.load('hg1'), uci.load('network'), callStatus(), uci.load('hg1_services').catch(function() {})
    ]); },
    render: function(data) {
        var st = data[2], m = new form.Map('hg1', _('Internet connection'),
            _('Set up Internet access and choose which tagged services go directly to Ethernet.'));
        m.chain('network');
        var s = m.section(form.NamedSection, 'main', 'datapath'), o;
        s.addremove = false;
        o = s.option(form.ListValue, 'mode', _('Operating mode'));
        var operatingMode = o;
        o.value('router', _('Router with routing, NAT and firewall'));
        o.value('half_bridge', _('PPPoE half bridge'));
        o.value('passthrough', _('Pass all service VLANs transparently to Ethernet'));
        o.rmempty = false;
        o.write = function(section, value) {
            uci.set('hg1', section, 'mode', value);
            if (value === 'half_bridge')
                uci.set('network', 'wan', 'proto', 'pppoe');
        };
        o.description = _('Half bridge hands the PPPoE IPv4 address to one Ethernet client. VLAN passthrough lets the Ethernet router establish its own session and preserves received tags.');
        o = s.option(form.Value, 'half_bridge_mac', _('Ethernet client MAC'));
        o.depends('mode', 'half_bridge');
        o.rmempty = false;
        o.retain = true;
        o.datatype = 'macaddr';
        o.validate = function(section, value) {
            return /^[0-9a-f][02468ace](:[0-9a-f]{2}){5}$/i.test(value) && value !== '00:00:00:00:00:00' ||
                _('Enter a unicast MAC address for the client that will receive the PPPoE IPv4 address.');
        };
        o.description = _('The client receives the negotiated IPv4 address and classless routes through DHCP. Use the LAN address for local management.');

        function wan(type, field, label) {
            var v = s.option(type, 'wan_' + field, label);
            v.uciconfig = 'network'; v.ucisection = 'wan'; v.ucioption = field;
            v.depends('hg1.main.mode', 'router');
            v.retain = true;
            return v;
        }
        o = wan(form.ListValue, 'proto', _('WAN protocol'));
        o.value('none', _('Disabled')); o.value('pppoe', _('PPPoE')); o.value('dhcp', _('DHCP (IPoE)')); o.value('static', _('Static address'));
        var wanProtocol = o;
        o.rmempty = false;
        o = s.option(form.Value, '_service_vlan', _('WAN service VLAN'));
        o.depends('mode', 'router'); o.depends('mode', 'half_bridge');
        o.datatype = 'range(0,4094)'; o.rmempty = false;
        o.retain = true;
        o.description = _('Use 0 for untagged traffic. In automatic OMCI mode this is the local VLAN after the operator treatment; in manual mode it is the GPON wire VLAN. Passthrough forwards all service VLANs regardless of this router setting.');
        o.cfgvalue = function() { var d = uci.get('network', 'wan', 'device') || 'gpon0'; return d == 'gpon0' ? '0' : d.replace(/^gpon0\./, ''); };
        o.write = function(section, value) { uci.set('network', 'wan', 'device', +value ? 'gpon0.' + Number(value) : 'gpon0'); };
        var wanVlan = o;
        o.validate = function(section, value) {
            var direct = L.toArray(uci.get('hg1', section, 'bridge_vlan')).map(Number);
            return operatingMode.formvalue(section) !== 'router' ||
                wanProtocol.formvalue(section) === 'none' || !direct.includes(Number(value)) ||
                _('This VLAN is listed under Direct bridge VLANs.');
        };
        o = s.option(form.DynamicList, 'bridge_vlan', _('Direct bridge VLANs'));
        o.depends('mode', 'router');
        o.retain = true;
        o.datatype = 'range(1,4094)';
        o.description = _('Frames on these tagged VLANs pass between GPON and Ethernet. Enter the outer VLAN ID seen at Ethernet after any downstream VLAN treatment.');
        o.validate = function(section, value) {
            var selected = Number(value);
            var active = [];
            if (wanProtocol.formvalue(section) !== 'none')
                active.push(Number(wanVlan.formvalue(section)));
            if (uci.get('hg1_services', 'voice', 'enabled') === '1')
                active.push(Number(uci.get('hg1_services', 'voice', 'vid')));
            if (st.iptv?.installed && st.iptv.conflict == null && uci.get('hg1_services', 'iptv', 'enabled') === '1') {
                active.push(Number(uci.get('hg1_services', 'iptv', 'membership_vid')));
                active.push(Number(uci.get('hg1_services', 'iptv', 'data_vid')));
            }
            return !active.includes(selected) || _('This VLAN is assigned to a routed service.');
        };

        o = wan(form.Value, 'username', _('PPPoE username'));
        o.deps = [{ 'hg1.main.mode': 'router', 'network.main.wan_proto': 'pppoe' }, { 'hg1.main.mode': 'half_bridge' }];
        o = wan(form.Value, 'password', _('PPPoE password')); o.password = true;
        o.deps = [{ 'hg1.main.mode': 'router', 'network.main.wan_proto': 'pppoe' }, { 'hg1.main.mode': 'half_bridge' }];
        o = wan(form.Value, 'mtu', _('PPP MTU')); o.datatype = 'range(1280,1492)'; o.placeholder = '1492';
        o.deps = [{ 'hg1.main.mode': 'router', 'network.main.wan_proto': 'pppoe' }, { 'hg1.main.mode': 'half_bridge' }];
        o.description = _('The Ethernet device stays at 1500 bytes so PPPoE can carry a 1492-byte IP packet.');
        o = wan(form.Value, 'ipaddr', _('Static IPv4 address')); o.datatype = 'ip4addr'; o.deps = [{ 'hg1.main.mode': 'router', 'network.main.wan_proto': 'static' }];
        o = wan(form.Value, 'netmask', _('IPv4 netmask')); o.datatype = 'ip4addr'; o.deps = [{ 'hg1.main.mode': 'router', 'network.main.wan_proto': 'static' }];
        o = wan(form.Value, 'gateway', _('IPv4 gateway')); o.datatype = 'ip4addr'; o.deps = [{ 'hg1.main.mode': 'router', 'network.main.wan_proto': 'static' }];

        o = s.option(form.ListValue, 'ipv6', _('IPv6'));
        o.value('auto', _('Automatic'));
        o.value('0', _('Disabled'));
        o.depends('mode', 'router');
        o.retain = true;
        o.rmempty = false;

        o = s.option(form.ListValue, 'omci_policy', _('Operator VLAN rules'));
        o.value('auto', _('Apply the OLT configuration'));
        o.value('manual', _('Keep the GPON tags for local configuration'));
        o.default = 'auto'; o.rmempty = false; o.retain = true;
        o.depends('mode', 'router'); o.depends('mode', 'half_bridge');
        o.description = _('Automatic mode applies the selected OMCI service, priority mapping and VLAN treatment. Passthrough and enabled manual VLAN translations preserve the wire tags at this boundary and bypass automatic treatment.');
        o = s.option(form.ListValue, 'omci_endpoint', _('OMCI service endpoint'));
        o.value('0', _('Automatic: prefer VEIP, otherwise Ethernet UNI'));
        o.value('329', _('VEIP'));
        o.value('11', _('Ethernet UNI (PPTP)'));
        o.value('65535', _('VEIP and Ethernet UNI'));
        o.default = '0'; o.rmempty = false; o.retain = true;
        o.depends({ mode: 'router', omci_policy: 'auto' });
        o.depends({ mode: 'half_bridge', omci_policy: 'auto' });
        o.description = _('Select both endpoints when the operator provisions separate services on VEIP and Ethernet UNI. Each service uses its local VLAN after the operator’s VLAN treatment.');
        o = s.option(form.ListValue, 'passthrough_endpoint', _('Passthrough service endpoints'));
        o.value('0', _('Automatic (prefer VEIP, otherwise Ethernet UNI)'));
        o.value('329', _('VEIP'));
        o.value('11', _('Ethernet UNI (PPTP)'));
        o.value('65535', _('VEIP and Ethernet UNI'));
        o.retain = true; o.rmempty = false;
        o.depends('mode', 'passthrough');
        o.cfgvalue = function(section) {
            return uci.get('hg1', section, 'passthrough_endpoint') ||
                uci.get('hg1', section, 'omci_endpoint') || '0';
        };
        o.description = _('Use both endpoints when the OLT provisions services on each. Received tags are preserved and upstream traffic uses the GEM selected by the service rules.');
        o = s.option(form.ListValue, 'acceleration', _('Forwarding acceleration'));
        o.value('off', _('Disabled'));
        o.value('software', _('Software flow offload'));
        o.value('hardware', _('Hardware L34 offload (experimental)'));
        o.depends('mode', 'router');
        o.retain = true;
        o.rmempty = false;
        o.description = _('Hardware acceleration is experimental and has not been verified on this device. Automatic OMCI treatment and direct bridge VLANs keep hardware offload disabled. Manual VLAN translation disables both forms of offload so that packets traverse the configured rules.');
        return m.render().then(function(node) {
            var children = [E('p', { 'class': st.persistent ? 'alert-message success' : 'alert-message warning' },
                st.persistent ? _('Configuration is stored on the persistent JFFS2 overlay.') : _('Configuration is currently in RAM and will not survive reboot.'))];
            if (uci.get('hg1', 'main', 'mode') === 'half_bridge') {
                var half = st.half_bridge || {};
                var message = half.state === 'active' ? _('IPv4 address available to the Ethernet client: %s').format(half.address) :
                    half.state === 'error' ? _('Could not share the PPPoE address. Check the system log.') :
                    _('Waiting for the PPPoE address.');
                children.push(E('p', { 'class': half.state === 'active' ? 'alert-message success' : 'alert-message warning' }, message));
            }
            children.push(node);
            return E('div', {}, children);
        });
    }
});
