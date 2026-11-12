'use strict';
'require view';
'require form';
'require uci';
'require rpc';

var getTelemetry = rpc.declare({ object: 'hg1', method: 'telemetry_get', expect: { values: {} } });
var setTelemetry = rpc.declare({ object: 'hg1', method: 'telemetry_set', params: ['text'], expect: { '': {} } });
var defaults = {
    ENABLED: '0', TRANSPORT: 'http', HOST: '192.168.1.2', PORT: '9999', RUTA: '/', SN: '',
    POLL: '10', HEARTBEAT: '60', MIN_GAP: '1', TIMEOUT: '3',
    FIELD_MAP: '1111111' + '0'.repeat(62), GROUP1: 'optical', GROUP2: 'system', GROUP3: 'pon',
    MQTT_HOST: '192.168.1.2', MQTT_PORT: '1883', MQTT_CLIENT: '', MQTT_USER: '', MQTT_PASS: '',
    MQTT_QOS: '0', MQTT_KEEPALIVE: '60', MQTT_RETAIN: '1', TOPIC_MODE: 'separate', STREAM_MAP: '11111',
    TOPIC_SINGLE: 'openpon/{station_id}/{kind}', TOPIC_SNAPSHOT: 'openpon/{station_id}/telemetry',
    TOPIC_ALARM_STATE: 'openpon/{station_id}/alarm-state', TOPIC_ALARM_EVENT: 'openpon/{station_id}/alarm-event',
    TOPIC_AVAILABILITY: 'openpon/{station_id}/availability', TOPIC_INVENTORY: 'openpon/{station_id}/inventory'
};

return view.extend({
    load: function() { return Promise.all([uci.load('ont_mongoose'), getTelemetry()]); },
    render: function(data) {
        var m = this.serviceMap = new form.Map('ont_mongoose', _('HG1 telemetry service'),
            _('The optional service sends measurements to your configured HTTP or MQTT collector. It is disabled by default to conserve memory. LuCI remains the primary management interface.'));
        var s = m.section(form.NamedSection, 'main', 'service'), o;
        o = s.option(form.Flag, 'enabled', _('Run the optional service')); o.rmempty = false;
        o = s.option(form.ListValue, 'listen', _('Legacy interface access'));
        o.value('127.0.0.1', _('Local service only')); o.value('0.0.0.0', _('Allow access from LAN'));
        o.rmempty = false;
        o = s.option(form.Value, 'port', _('Legacy interface port')); o.datatype = 'port'; o.rmempty = false;
        o.validate = function(section, value) { return value != '80' && value != '443' ? true : _('Ports 80 and 443 are reserved for LuCI.'); };
        o = s.option(form.Flag, 'tls', _('Require TLS for the legacy interface'));
        o.description = _('Requires an existing device certificate and key for the optional service. LuCI uses its own HTTPS configuration under System → Administration.');
        o.rmempty = false;
        var t = this.telemetryMap = new form.JSONMap({ settings: Object.assign({}, defaults, data[1]) }, _('Delivery settings'));
        t.readonly = !L.hasViewPermission();
        s = t.section(form.NamedSection, 'settings', 'settings');
        s.tab('general', _('General')); s.tab('http', _('HTTP')); s.tab('mqtt', _('MQTT')); s.tab('fields', _('Fields and topics'));
        function field(tab, key, label, datatype) {
            var v = s.taboption(tab, form.Value, key, label); v.rmempty = false;
            if (datatype) v.datatype = datatype;
            return v;
        }
        o = s.taboption('general', form.Flag, 'ENABLED', _('Send telemetry')); o.rmempty = false;
        o = s.taboption('general', form.ListValue, 'TRANSPORT', _('Transport')); o.value('http', 'HTTP'); o.value('mqtt', 'MQTT'); o.rmempty = false;
        field('general', 'SN', _('Station identifier'), 'maxlength(63)').optional = true;
        field('general', 'POLL', _('Measurement interval (seconds)'), 'range(1,3600)');
        field('general', 'HEARTBEAT', _('Heartbeat interval (seconds)'), 'range(1,86400)');
        field('general', 'MIN_GAP', _('Minimum delivery gap (seconds)'), 'range(0,3600)');
        field('general', 'TIMEOUT', _('Delivery timeout (seconds)'), 'range(1,3600)');
        field('http', 'HOST', _('Collector IPv4 address'), 'ip4addr');
        field('http', 'PORT', _('Collector port'), 'port');
        field('http', 'RUTA', _('Collector path'), 'maxlength(95)');
        field('mqtt', 'MQTT_HOST', _('Broker address'), 'host(0)');
        field('mqtt', 'MQTT_PORT', _('Broker port'), 'port');
        field('mqtt', 'MQTT_CLIENT', _('Client identifier'), 'maxlength(63)').optional = true;
        field('mqtt', 'MQTT_USER', _('Username'), 'maxlength(63)').optional = true;
        o = field('mqtt', 'MQTT_PASS', _('Password'), 'maxlength(63)'); o.password = true; o.optional = true;
        o = s.taboption('mqtt', form.ListValue, 'MQTT_QOS', _('Quality of service')); o.value('0', '0'); o.value('1', '1'); o.rmempty = false;
        field('mqtt', 'MQTT_KEEPALIVE', _('Keepalive (seconds)'), 'range(15,3600)');
        o = s.taboption('mqtt', form.Flag, 'MQTT_RETAIN', _('Retain state messages')); o.rmempty = false;
        o = s.taboption('fields', form.ListValue, 'TOPIC_MODE', _('Topic layout')); o.value('separate', _('Separate streams')); o.value('single', _('Single topic')); o.rmempty = false;
        o = field('fields', 'STREAM_MAP', _('Enabled streams'));
        o.description = _('Five 0/1 values select snapshot, alarm state, alarm event, availability and inventory.');
        o = field('fields', 'FIELD_MAP', _('Measurement groups'));
        o.description = _('In the 69-position map, 0 omits a field, 1 keeps it at the top level, and 2–4 use groups 1–3. Existing legacy maps are also accepted.');
        [1,2,3].forEach(function(n) { field('fields', 'GROUP' + n, _('Group %s name').format(n), 'maxlength(24)'); });
        [['TOPIC_SINGLE', _('Single topic')], ['TOPIC_SNAPSHOT', _('Snapshot topic')],
         ['TOPIC_ALARM_STATE', _('Alarm state topic')], ['TOPIC_ALARM_EVENT', _('Alarm event topic')],
         ['TOPIC_AVAILABILITY', _('Availability topic')], ['TOPIC_INVENTORY', _('Inventory topic')]].forEach(function(f) {
            field('fields', f[0], f[1], 'maxlength(127)');
        });
        return Promise.all([m.render(), t.render()]).then(function(nodes) { return E('div', {}, nodes); });
    },
    handleSave: function() {
        return this.telemetryMap.save().then(L.bind(function() {
            var text = Object.keys(defaults).map(L.bind(function(key) {
                var value = this.telemetryMap.data.get('json', 'settings', key);
                return key + '=' + (value == null ? '' : value);
            }, this)).join('\n') + '\n';
            return setTelemetry(text);
        }, this)).then(L.bind(function(result) {
            if (!result.ok) throw new Error(result.error || _('Telemetry save failed'));
            return this.serviceMap.save();
        }, this));
    }
});
