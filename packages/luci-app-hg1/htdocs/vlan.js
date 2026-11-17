'use strict';
'require view';
'require form';
'require uci';
return view.extend({
    load: function() { return uci.load('hg1'); },
    render: function() {
        var m = new form.Map('hg1', _('VLAN translation'),
            _('Rules run on GPON service traffic in router and passthrough modes, independently of VEIP or PPTP Ethernet UNI association. The first matching rule in each direction wins. Unmatched frames retain their tags. Configure the return direction separately. Translation forces software and hardware flow offload off.'));
        var s = m.section(form.GridSection, 'vlan_rule', _('Translation rules'));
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
        return m.render();
    }
});
