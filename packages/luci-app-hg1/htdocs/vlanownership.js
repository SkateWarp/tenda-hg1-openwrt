'use strict';
'require baseclass';
'require rpc';
'require uci';

var lookup = rpc.declare({
    object: 'hg1', method: 'vlan_ownership', params: ['sections'], reject: true
});

return baseclass.extend({
    load: function() {
        return uci.load('network').then(function() {
            var rows = [];
            function collect(type, fields) {
                uci.sections('network', type).forEach(function(section) {
                    var row = { '.type': type, '.name': section['.name'] };
                    fields.forEach(function(field) {
                        if (typeof section[field] === 'string')
                            row[field] = section[field];
                    });
                    if (type === 'device' && section.type === 'bridge')
                        row.ports = L.toArray(section.ports);
                    rows.push(row);
                });
            }
            collect('device', ['type', 'name', 'ifname', 'vid']);
            collect('interface', ['proto', 'disabled', 'device']);
            return lookup(rows);
        }).then(function(result) {
            if (!Array.isArray(result.outer))
                throw new Error(_('Unable to read VLAN assignments.'));
            return result;
        });
    }
});
