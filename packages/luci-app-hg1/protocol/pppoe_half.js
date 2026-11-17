'use strict';
'require form';
'require network';
'require protocol.pppoe as pppoe';

return network.registerProtocol('pppoe_half', {
	getI18n: function() {
		return _('PPPoE half bridge');
	},

	getIfname: pppoe.prototype.getIfname,

	getPackageName: function() {
		return 'tenda-hg1-port-policy';
	},

	isCreateable: function(name) {
		return Promise.resolve(name === 'wan' || _('PPPoE half bridge is available on the WAN interface.'));
	},

	renderFormOptions: function(s) {
		const first = s.children.length;
		pppoe.prototype.renderFormOptions.call(this, s);
		const ipv6 = s.children.slice(first).filter(option =>
			['ppp_ipv6', 'reqprefix', 'norelease'].includes(option.option));
		s.children = s.children.filter(option => !ipv6.includes(option));
		s.tabs.advanced.children = s.tabs.advanced.children.filter(option => !ipv6.includes(option));
		const mac = s.taboption('general', form.Value, 'half_bridge_mac', _('Ethernet client MAC'),
			_('This client receives the negotiated IPv4 address and classless routes through DHCP.'));
		mac.datatype = 'macaddr';
		mac.rmempty = false;
		mac.validate = function(section, value) {
			if (section !== 'wan')
				return _('PPPoE half bridge is available on the WAN interface.');
			return /^[0-9a-f][02468ace](:[0-9a-f]{2}){5}$/i.test(value) &&
				value !== '00:00:00:00:00:00' || _('Enter a unicast MAC address.');
		};
	}
});
