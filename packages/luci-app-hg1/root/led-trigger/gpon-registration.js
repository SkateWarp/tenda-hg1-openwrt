'use strict';
'require baseclass';

return baseclass.extend({
	trigger: _('GPON registration'),
	description: _('Blink during registration and stay lit while the optical connection is operational.'),
	kernel: true,
	addFormOptions() {}
});
