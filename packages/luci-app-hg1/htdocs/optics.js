'use strict';
'require view';
'require form';
'require uci';
'require rpc';
'require poll';
'require ui';

var callStatus = rpc.declare({ object: 'hg1', method: 'status', expect: { '': {} } });
var callRecover = rpc.declare({ object: 'hg1', method: 'optical_recover', expect: { '': {} } });
var opticalActionPending = false;

function statusNode(st) {
    var h = st.health || {}, o = st.optical || {}, rows = [
        [_('GPON state'), h.onu_state == null ? _('Unavailable') : 'O' + h.onu_state],
        [_('Loss of signal'), h.los == null || h.los < 0 ? _('Unknown') : h.los ? _('Yes') : _('No')],
        [_('Optical startup'), st.runtime == null ? _('Unavailable') : st.runtime.error ? _('Fault') : st.runtime.running ? _('Running') : _('Stopped')],
        [_('Calibration'), st.calibration && st.calibration.plan_valid ? _('Validated from this unit') : _('Not available')]
    ];
    var profiles = { generic: _('Generic'), zte: _('ZTE'), huawei: _('Huawei') };
    rows.push([_('Active OMCI profile'), profiles[h.omci_profile] || _('Unavailable')]);
    if (h.omci_profile === 'huawei') {
        var clock = [ _('Disabled'), _('Waiting for the OLT'), _('Pending'), _('Updated'), _('Failed') ];
        rows.push([_('OLT clock'), clock[h.hg1_olt_clock] || _('Unavailable')]);
        rows.push([_('Downstream queue policy'), h.hg1_huawei_qos_error ? _('Switch error') :
            h.hg1_huawei_qos_active === 1 ? _('Applied') : _('Default')]);
    }
    if (h.omci_fake_ok_replies > 0)
        rows.push([_('OMCI replies changed to OK'), h.omci_fake_ok_replies]);
    [[ 'rx_dbm', _('Receive power'), 'dBm' ], [ 'tx_dbm', _('Transmit power'), 'dBm' ],
     [ 'temperature_c', _('Temperature'), '°C' ], [ 'voltage_v', _('Voltage'), 'V' ], [ 'bias_ma', _('Bias current'), 'mA' ]].forEach(function(x) {
        rows.push([x[1], o[x[0]] == null ? _('Unavailable') : Number(o[x[0]]).toFixed(2) + ' ' + x[2]]);
    });
    var runtime = st.runtime || {};
    var recovery = runtime.recovery || {};
    var recoveryStates = { idle: _('Ready'), pending: _('Waiting to recover'), recovering: _('Recovering'),
        recovered: _('Recovered'), failed: _('Recovery failed'), cancelled: _('Cancelled'),
        exhausted: _('Automatic retry limit reached'),
        blocked: recovery.allowed === 1 ? _('Shutdown retry needed') : _('Recovery unavailable') };
    if (recovery.state) {
        rows.push([_('Recovery'), recoveryStates[recovery.state] || _('Unavailable')]);
        rows.push([_('Successful recoveries'), String(recovery.successes || 0)]);
    }
    var opticalRestartAvailable = runtime.restart_allowed === 1 ||
        (runtime.restart_allowed === 0 && runtime.running === 1 && runtime.error === 0);
    return E('div', {}, [st.optical_pending ? E('p', { 'class': 'alert-message warning' },
            opticalRestartAvailable ? _('Saved optical changes apply when the optical service starts again.') :
            _('Saved optical changes require a reboot.')) : '',
        E('table', { 'class': 'table' }, rows.map(function(r) { return E('tr', { 'class': 'tr' }, [E('td', { 'class': 'td' }, r[0]), E('td', { 'class': 'td' }, r[1])]); })),
        recovery.state ? E('p', {}, E('button', { 'class': 'cbi-button cbi-button-action',
            'disabled': (opticalActionPending || recovery.allowed !== 1 || st.optical_pending) ? true : null,
            'click': function(ev) {
                var button = ev.currentTarget;
                opticalActionPending = true;
                button.disabled = true;
                return callRecover().then(function(result) {
                    if (!result.ok) throw new Error(result.error || _('Optical recovery failed.'));
                    ui.addNotification(null, E('p', _('Optical recovery completed. Registration and service setup can now resume.')), 'info');
                }).catch(function(error) {
                    ui.addNotification(null, E('p', error.message), 'error');
                }).finally(function() { opticalActionPending = false; button.disabled = true; });
            }
        }, _('Recover optics'))) : ''
    ]);
}

function printable(max) {
    return function(section, value) { return !value || (value.length <= max && /^[\x20-\x7e]*$/.test(value)) ? true : _('Use at most %s printable ASCII characters.').format(max); };
}

return view.extend({
    load: function() { return Promise.all([uci.load('gpon'), callStatus()]); },
    render: function(data) {
        var m = new form.Map('gpon', _('Identity and optics'),
            _('Calibration comes from this device’s factory data. Identity overrides are stored in the writable configuration and never rewrite factory data. The saved identity is applied when the optical service starts.'));
        var s = m.section(form.NamedSection, 'optical', 'optical', _('Optical operation')), o;
        o = s.option(form.Flag, 'enabled', _('Enable optical startup')); o.default = '1'; o.rmempty = false;
        o.description = _('Disabling stops optical transmission.');
        o = s.option(form.ListValue, 'recovery', _('Recovery policy'));
        o.value('automatic', _('Automatic')); o.value('manual', _('Manual'));
        o.default = 'automatic'; o.rmempty = false;
        o.description = _('Automatic recovery handles future bus faults, with at most two attempts in ten minutes. Use Recover optics to retry an existing fault. Every attempt verifies shutdown before restarting.');
        if (!data[1].runtime || !data[1].runtime.recovery) {
            o.readonly = true;
            o.description = _('Recovery is not available with the running firmware.');
        }
        s = m.section(form.NamedSection, 'identity', 'gpon', _('Identity'));
        s.addremove = false;
        o = s.option(form.ListValue, 'source', _('Identity source')); o.value('factory', _('Saved device identity')); o.value('manual', _('Manual overrides')); o.rmempty = false;
        o.description = _('The saved identity may include changes made by earlier firmware. Manual overrides do not change that protected copy.');
        o = s.option(form.Value, 'sn', _('GPON serial number')); o.depends('source', 'manual');
        o.retain = true;
        o.description = _('Four vendor characters followed by eight hexadecimal digits. Empty keeps the saved serial.');
        o.validate = function(section, value) { return !value || /^[A-Za-z0-9]{4}[0-9a-fA-F]{8}$/.test(value) ? true : _('Expected a serial such as TEST01234567.'); };
        o = s.option(form.ListValue, 'ploam_mode', _('PLOAM password source'));
        o.value('stored', _('Saved device password')); o.value('custom', _('Custom password')); o.value('empty', _('Empty password'));
        o.depends('source', 'manual'); o.retain = true; o.rmempty = false;
        o.cfgvalue = function(section) {
            return uci.get('gpon', section, 'ploam_mode') || (uci.get('gpon', section, 'ploam_passwd') ? 'custom' : 'stored');
        };
        o.description = _('Empty password sends ten zero bytes and does not reuse the saved password.');
        o = s.option(form.Value, 'ploam_passwd', _('PLOAM password')); o.password = true; o.depends({ source: 'manual', ploam_mode: 'custom' });
        o.retain = true;
        o.validate = function(section, value) { return /^[\x20-\x7e]{1,10}$/.test(value || '') || /^[0-9a-fA-F]{20}$/.test(value || '') ? true : _('Use up to 10 ASCII characters or exactly 20 hexadecimal digits. Select Empty password to send no password.'); };
        [[ 'loid', _('LOID'), 24 ], [ 'loid_passwd', _('LOID password'), 12 ],
         [ 'vendor_id', _('OMCI vendor ID'), 4 ], [ 'hw_ver', _('Hardware version'), 14 ], [ 'model', _('Equipment ID'), 20 ],
         [ 'sw_ver1', _('Software version 0'), 14 ], [ 'sw_ver2', _('Software version 1'), 14 ]].forEach(function(f) {
            o = s.option(form.Value, f[0], f[1]); o.depends('source', 'manual'); o.validate = printable(f[2]);
            o.retain = true;
            o.password = /passwd/.test(f[0]);
            o.description = _('Empty keeps the saved value, or the firmware version for software fields.');
        });
        o = s.option(form.Value, 'product_code', _('Product code')); o.depends('source', 'manual'); o.datatype = 'range(0,65535)';
        o.retain = true;
        o = s.option(form.Value, 'mac', _('LAN MAC address')); o.depends('source', 'manual'); o.datatype = 'macaddr';
        o.retain = true;
        o = s.option(form.ListValue, 'farend', _('OLT compatibility mode'));
        o.value('', _('Automatic')); o.value('generic', _('Generic')); o.value('zte', _('ZTE'));
        var available = data[1].health && data[1].health.hg1_huawei_available === 1;
        if (available || uci.get('gpon', 'identity', 'farend') === 'huawei')
            o.value('huawei', available ? _('Huawei') : _('Huawei (driver unavailable)'));
        o.description = _('The profile is applied when the optical service starts.');
        o = s.option(form.Flag, 'fake_ok', _('OMCI Fake OK')); o.default = '0'; o.rmempty = false;
        o.description = _('Send success replies for failed OMCI requests in compatible reply formats. The driver still tracks which operations actually applied.');
        o = s.option(form.Flag, 'olt_clock', _('Allow the OLT to update the clock'));
        o.depends('farend', 'huawei'); o.retain = true;
        o.description = _('Interprets the OLT calendar and time as UTC.');
        o = s.option(form.ListValue, 'omcc_version', _('OMCC version'));
        o.value('0', _('Automatic'));
        [128,129,130,131,132,133,134,160,161,162,163].forEach(function(v) { o.value(String(v), '0x' + v.toString(16)); });
        o.depends('source', 'manual'); o.retain = true;
        o = s.option(form.Value, 'service_vlan', _('GPON service VLAN (OMCI)'));
        o.datatype = 'range(0,4094)'; o.placeholder = _('Automatic from WAN device');
        o.description = _('When VLAN translation changes the provider-facing outer VLAN, set that outer VLAN here. This is independent of the local WAN VLAN. Empty follows the WAN device; 0 means untagged.');
        var status = E('div', {}, statusNode(data[1]));
        poll.add(function() { return callStatus().then(function(st) { status.replaceChildren(statusNode(st)); }); }, 10);
        return m.render().then(function(node) { return E('div', {}, [status, node]); });
    }
});
