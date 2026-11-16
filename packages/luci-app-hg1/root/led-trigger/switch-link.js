'use strict';
'require baseclass';

return baseclass.extend({
	trigger: _('Ethernet switch link and activity'),
	description: _('Use the physical switch port wired to this LED. Select this trigger for the LAN indicator to show link and traffic.'),
	kernel: true,
	addFormOptions: function(s) {}
});
