'use strict';
'require view';
'require form';
'require uci';
'require rpc';
'require poll';
'require ui';

var callStatus = rpc.declare({ object: 'hg1', method: 'status', expect: { '': {} } });
var callDefaults = rpc.declare({ object: 'hg1', method: 'identity_defaults', expect: { '': {} } });
var callRecover = rpc.declare({ object: 'hg1', method: 'optical_recover', expect: { '': {} } });
var opticalActionPending = false;

// The driver reports negative Linux MIPS errno values, including ETIMEDOUT at 145.
function opticalError(code) {
    var names = { 1: 'EPERM', 2: 'ENOENT', 5: 'EIO', 6: 'ENXIO', 11: 'EAGAIN',
        16: 'EBUSY', 19: 'ENODEV', 22: 'EINVAL', 122: 'EOPNOTSUPP', 140: 'EREMOTEIO', 145: 'ETIMEDOUT', 151: 'ESTALE' };
    return names[-code] ? names[-code] + ' (' + code + ')' : String(code);
}

function statusNode(st) {
    var runtime = st.runtime || {};
    var h = st.health || {}, o = st.optical || {}, rows = [
        [_('GPON state'), h.onu_state == null ? _('Unavailable') : 'O' + h.onu_state],
        [_('Loss of signal'), h.los == null || h.los < 0 ? _('Unknown') : h.los ? _('Yes') : _('No')],
        [_('Optical driver'), st.runtime == null ? _('Unavailable') : runtime.error < 0 ?
            opticalError(runtime.error) : runtime.running ? _('Running') : _('Stopped')],
        [_('Calibration'), st.calibration && st.calibration.plan_valid ? _('Validated from this unit') : _('Not available')]
    ];
    if (h.nic_reset_pending === 1)
        rows.push([_('Network interface reset'), _('Pending')]);
    if (h.o5_lost > 0)
        rows.push([_('Times the ONU left O5'), String(h.o5_lost)]);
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
    if (runtime.retry_error < 0)
        rows.push([_('Cold restart error'), opticalError(runtime.retry_error)]);
    var recovery = runtime.recovery || {};
    var recoveryStates = { idle: _('Ready'), pending: _('Waiting to recover'), recovering: _('Recovering'),
        recovered: _('Recovered'), failed: recovery.last_result < 0 ? _('Recovery failed') : _('Fault detected'), cancelled: _('Cancelled'),
        exhausted: _('Automatic retry limit reached'),
        blocked: recovery.allowed === 1 ? _('Shutdown retry needed') : _('Recovery unavailable') };
    if (recovery.state) {
        rows.push([_('Recovery'), recoveryStates[recovery.state] || _('Unavailable')]);
        if (recovery.first_error < 0 && recovery.first_error !== runtime.error && recovery.first_error !== recovery.last_error)
            rows.push([_('First recorded optical fault'), opticalError(recovery.first_error)]);
        if (recovery.last_error < 0 && recovery.last_error !== runtime.error)
            rows.push([_('Last recorded optical fault'), opticalError(recovery.last_error)]);
        if (recovery.last_result < 0)
            rows.push([_('Last recovery error'), opticalError(recovery.last_result)]);
        if (recovery.stop_error < 0)
            rows.push([_('Optical shutdown error'), opticalError(recovery.stop_error)]);
        if (recovery.attempts > 0)
            rows.push([_('Cold recovery attempts'), String(recovery.attempts)]);
        if (recovery.successes > 0)
            rows.push([_('Successful recoveries'), String(recovery.successes)]);
        if (runtime.error < 0 && recovery.policy === 'automatic' && Number.isInteger(recovery.auto_remaining))
            rows.push([_('Automatic attempts remaining'), String(recovery.auto_remaining)]);
    }
    var opticalRestartAvailable = runtime.restart_allowed === 1 ||
        (runtime.restart_allowed === 0 && runtime.running === 1 && runtime.error === 0);
    var serviceVlanPending = st.optical_pending_reason === 'service-vlan';
    var pending = serviceVlanPending ? _('The saved service VLAN is pending.') :
        opticalRestartAvailable ? _('Saved optical changes apply when the optical service starts again.') :
        _('Saved optical changes require a reboot.');
    return E('div', {}, [st.optical_pending ? E('p', { 'class': 'alert-message warning' },
            pending) : '',
        E('table', { 'class': 'table' }, rows.map(function(r) { return E('tr', { 'class': 'tr' }, [E('td', { 'class': 'td' }, r[0]), E('td', { 'class': 'td' }, r[1])]); })),
        recovery.state ? E('p', {}, E('button', { 'class': 'cbi-button cbi-button-action',
            'disabled': (opticalActionPending || recovery.allowed !== 1 || (st.optical_pending && !serviceVlanPending)) ? true : null,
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
    load: function() { return Promise.all([uci.load('gpon'), callStatus(), callDefaults().catch(function() { return { available: false, values: {}, secrets: {} }; })]); },
    render: function(data) {
        var defaults = data[2] || {}, values = defaults.values || {}, secrets = defaults.secrets || {};
        function fallback(key) { return values[key] || (defaults.available ? _('No saved value') : _('Saved value unavailable')); }
        var m = new form.Map('gpon', _('Identity and optics'),
            _('Calibration comes from this device’s factory data. Identity overrides are stored in the writable configuration and never rewrite factory data. The saved identity is applied when the optical service starts.'));
        var s = m.section(form.NamedSection, 'optical', 'optical', _('Optical operation')), o;
        o = s.option(form.Flag, 'enabled', _('Enable optical startup')); o.default = o.disabled; o.rmempty = false;
        o.description = _('Local optical driver setting; no OMCI ME. Disabling stops optical transmission.');
        o = s.option(form.ListValue, 'recovery', _('Recovery policy'));
        o.value('automatic', _('Automatic')); o.value('manual', _('Manual'));
        o.default = 'automatic'; o.rmempty = false;
        o.description = _('Local driver policy; no OMCI ME. Automatic recovery handles future bus faults, with at most two attempts in ten minutes. Use Recover optics to retry an existing fault. Every attempt verifies shutdown before restarting.');
        if (!data[1].runtime || !data[1].runtime.recovery) {
            o.readonly = true;
            o.description = _('Recovery is not available with the running firmware.');
        }
        s = m.section(form.NamedSection, 'identity', 'gpon', _('Identity'));
        s.addremove = false;
        o = s.option(form.ListValue, 'source', _('Identity source')); o.value('factory', _('Saved device identity')); o.value('manual', _('Manual overrides')); o.rmempty = false;
        o.description = _('Local identity-source selection; no dedicated OMCI ME. The saved copy may include earlier firmware changes. Manual overrides do not rewrite it.');
        o = s.option(form.Value, 'sn', _('GPON serial number')); o.depends('source', 'manual');
        o.retain = true;
        o.placeholder = fallback('sn');
        o.description = _('ME 256 (ONU-G), instance 0, attribute 3 (Serial number); also used in GPON PLOAM activation. Empty uses the saved serial.');
        o.validate = function(section, value) { return !value || /^[A-Za-z0-9]{4}[0-9a-fA-F]{8}$/.test(value) ? true : _('Expected a serial such as TEST01234567.'); };
        o = s.option(form.ListValue, 'ploam_mode', _('PLOAM password source'));
        o.value('stored', _('Saved device password')); o.value('custom', _('Custom password')); o.value('empty', _('Empty password'));
        o.depends('source', 'manual'); o.retain = true; o.rmempty = false;
        o.cfgvalue = function(section) {
            return uci.get('gpon', section, 'ploam_mode') || (uci.get('gpon', section, 'ploam_passwd') ? 'custom' : 'stored');
        };
        o.description = _('GPON PLOAM authentication (G.984.3), outside the OMCI MIB. Empty password sends ten zero bytes.');
        o = s.option(form.Value, 'ploam_passwd', _('PLOAM password')); o.password = true; o.depends({ source: 'manual', ploam_mode: 'custom' });
        o.retain = true;
        o.placeholder = _('Custom password');
        o.description = _('GPON PLOAM authentication (G.984.3); no OMCI ME. Use the password source above for the saved or empty password.');
        o.validate = function(section, value) { return /^[\x20-\x7e]{1,10}$/.test(value || '') || /^[0-9a-fA-F]{20}$/.test(value || '') ? true : _('Use up to 10 ASCII characters or exactly 20 hexadecimal digits. Select Empty password to send no password.'); };
        [[ 'loid', _('LOID'), 24, _('ME 256 (ONU-G), attribute 10 (Logical ONU ID); CTC ME 65530, attribute 2. Empty uses the saved value.') ],
         [ 'loid_passwd', _('LOID password'), 12, _('ME 256 (ONU-G), attribute 11 (Logical password); CTC ME 65530, attribute 3. Empty uses the saved password.') ],
         [ 'vendor_id', _('OMCI vendor ID'), 4, _('ME 256 (ONU-G), attribute 1 (Vendor ID); also ME 6 (Circuit pack), attribute 5. Empty uses the saved value.') ],
         [ 'hw_ver', _('Hardware version'), 14, _('ME 256 (ONU-G), instance 0, attribute 2 (Version). Empty uses the saved hardware version.') ],
         [ 'model', _('Equipment ID'), 20, _('ME 257 (ONU2-G), instance 0, attribute 1 (Equipment ID). Empty uses the saved equipment ID.') ],
         [ 'sw_ver1', _('Software version 0'), 14, _('ME 7 (Software image), instance 0, attribute 1 (Version); also ME 6, attribute 4. Empty uses this firmware’s version.') ],
         [ 'sw_ver2', _('Software version 1'), 14, _('ME 7 (Software image), instance 1, attribute 1 (Version). Empty uses this firmware’s version.') ]].forEach(function(f) {
            o = s.option(form.Value, f[0], f[1]); o.depends('source', 'manual'); o.validate = printable(f[2]);
            o.retain = true;
            o.password = /passwd/.test(f[0]);
            o.placeholder = o.password ? (secrets[f[0]] ? _('Saved password') : _('No saved password')) : fallback(f[0]);
            o.description = f[3];
        });
        o = s.option(form.Value, 'product_code', _('Product code')); o.depends('source', 'manual'); o.datatype = 'range(0,65535)';
        o.retain = true;
        o.placeholder = fallback('product_code');
        o.description = _('ME 257 (ONU2-G), instance 0, attribute 3 (Vendor product code). Empty uses the saved value.');
        o = s.option(form.Value, 'mac', _('LAN MAC address')); o.depends('source', 'manual'); o.datatype = 'macaddr';
        o.retain = true;
        o.placeholder = fallback('mac');
        o.description = _('Local Ethernet base address. The derived or separately configured WAN address is reported by ME 134, attribute 2 (MAC address). Empty uses the saved base address.');
        o = s.option(form.ListValue, 'farend', _('OLT compatibility mode'));
        o.value('', _('Automatic')); o.value('generic', _('Generic')); o.value('zte', _('ZTE'));
        var available = data[1].health && data[1].health.hg1_huawei_available === 1;
        if (available || uci.get('gpon', 'identity', 'farend') === 'huawei')
            o.value('huawei', available ? _('Huawei') : _('Huawei (driver unavailable)'));
        o.description = _('Local OMCI compatibility profile; no single ME. Applied when the optical service starts.');
        o = s.option(form.Flag, 'fake_ok', _('OMCI Fake OK')); o.default = '0'; o.rmempty = false;
        o.description = _('OMCI message result handling; no dedicated ME. Send success replies for failed OMCI requests in compatible reply formats. The driver still tracks which operations actually applied.');
        o = s.option(form.Flag, 'olt_clock', _('Allow the OLT to update the clock'));
        o.depends('farend', 'huawei'); o.retain = true;
        o.description = _('Local permission for Huawei ME 350 calendar/time updates (attributes 8 and 9). Interprets the OLT time as UTC.');
        o = s.option(form.ListValue, 'omcc_version', _('OMCC version'));
        o.value('0', _('Automatic'));
        [128,129,130,131,132,133,134,160,161,162,163].forEach(function(v) { o.value(String(v), '0x' + v.toString(16)); });
        o.depends('source', 'manual'); o.retain = true;
        o.description = _('ME 257 (ONU2-G), instance 0, attribute 2 (OMCC version). Automatic follows the selected OLT compatibility profile.');
        var status = E('div', {}, statusNode(data[1]));
        poll.add(function() { return callStatus().then(function(st) { status.replaceChildren(statusNode(st)); }); }, 10);
        return m.render().then(function(node) { return E('div', {}, [status, node]); });
    }
});
