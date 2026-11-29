'use strict';
'require baseclass';

return baseclass.extend({
	trigger: _('GPON loss of signal'),
	description: _('Blink while the optical receiver reports a loss of signal.'),
	kernel: true,
	addFormOptions() {}
});
