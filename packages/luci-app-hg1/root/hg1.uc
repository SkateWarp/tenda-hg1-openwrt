// SPDX-License-Identifier: GPL-2.0-only
// Fixed, bounded GPON endpoints. Status never reads the full GPON dump or
// touches optical registers. Recovery delegates to the provisioner's checks.
'use strict';
import { open, rename, unlink, chmod, popen, access } from 'fs';
import { cursor } from 'uci';
import { iptv_configuration } from 'hg1_iptv';
import { network_mode, vlan_device_resolver, wan_service_vlans, service_vlan_owners } from 'hg1_network';

function textfile(path, limit) {
    let f = open(path, 'r');
    if (!f) return null;
    let text = f.read(limit + 1);
    f.close();
    return text != null && length(text) <= limit ? text : null;
}

function jsonfile(path, limit) {
    let text = textfile(path, limit);
    if (text == null) return null;
    try { return json(text); } catch (e) { return null; }
}

// Read only on page load, never on the recurring optical status poll.
// The fixed provisioner action shares the startup fallback rules and omits
// secret values. Accept only bounded, printable fields from its JSON.
function identity_defaults() {
    let pipe = popen('/etc/init.d/gpon_provision identity_defaults', 'r');
    if (!pipe) return { schema: 1, available: false, values: {}, secrets: {} };
    let body = pipe.read(4097), rc = pipe.close(), input;
    if (body == null || length(body) > 4096 || rc != 0)
        return { schema: 1, available: false, values: {}, secrets: {} };
    try { input = json(body); } catch (e) { input = null; }
    let output = { schema: 1, available: input?.schema == 1 && input.available === true,
        values: {}, secrets: {} };
    let sizes = { sn: 12, vendor_id: 4, hw_ver: 14, model: 20,
        product_code: 7, loid: 24, sw_ver1: 14, sw_ver2: 14, mac: 17 };
    if (input?.schema != 1) return output;
    for (let key, limit in sizes) {
        let value = input.values?.[key];
        if (type(value) == 'string' && length(value) <= limit &&
            match(value, /^[ -~]*$/)?.[0] == value) output.values[key] = value;
    }
    for (let key in ['ploam_passwd', 'loid_passwd'])
        output.secrets[key] = input.secrets?.[key] === true;
    return output;
}

// LuCI sends the topology visible in its UCI session, including pending edits.
function vlan_ownership(request) {
    let rows = request.args.sections;
    if (type(rows) != 'array') return { error: true };
    let by_type = { device: [], interface: [] }, wan;
    for (let row in rows) {
        if (type(row) != 'object' || index(['device', 'interface'], row['.type']) < 0)
            return { error: true };
        push(by_type[row['.type']], row);
        if (row['.type'] == 'interface' && row['.name'] == 'wan') wan = row;
    }
    let config = {
        foreach: (pkg, t, cb) => { for (let row in by_type[t]) cb(row); },
        get_all: (pkg, name) => name == 'wan' ? wan : null
    };
    let resolve = vlan_device_resolver(config);
    let owners = service_vlan_owners(config, resolve);
    return {
        service_owners: { voice: owners.voice, iptv: owners.iptv },
        outer: keys(owners.direct),
        wan_service_vlans: wan_service_vlans(config, resolve)
    };
}

function bounded_int(value, max) {
    return type(value) == 'int' && value >= 0 && value <= max;
}

// The flash partition can stay mounted when fstools puts a RAM upper on /.
function configuration_persistent() {
    let mounts = textfile('/proc/mounts', 32768);
    if (mounts == null) return null;
    let upper = false, paths = {};
    for (let line in split(mounts, '\n')) {
        let entry = split(line, ' '), path = entry[1];
        if (length(entry) < 4) continue;
        let options = split(entry[3], ','), rw = index(options, 'rw') >= 0;
        let flash = entry[0] == '/dev/mtdblock6' && entry[2] == 'jffs2' && rw;
        if (path == '/overlay') upper = flash;
        if (path == '/' || path == '/etc' || path == '/etc/config' || index(path, '/etc/config/') == 0) {
            paths[path] = flash ? 'flash' : rw && entry[2] == 'overlay' &&
                index(options, 'upperdir=/overlay/upper') >= 0 ? 'upper' : 'other';
        }
    }
    let config = paths['/etc/config'] ?? paths['/etc'] ?? paths['/'];
    if (config != 'flash' && !(config == 'upper' && upper)) return false;
    for (let path, storage in paths)
        if (index(path, '/etc/config/') == 0 && storage != 'flash' && !(storage == 'upper' && upper))
            return false;
    return true;
}

function status() {
    let c = cursor(), health = {}, runtime = jsonfile('/proc/hg1_optics', 4096);
    for (let line in split(textfile('/proc/gpon_health', 16384) || '', '\n')) {
        let m = match(line, /^(driver_ready|activation_ready|onu_state|los|nic_reset_pending|o5_lost|init_error|hg1_rx_profile_staged|hg1_identity_staged|hg1_huawei_available|hg1_huawei_qos_active|hg1_huawei_qos_error|hg1_olt_clock|hg1_olt_clock_error|omci_fake_ok_replies): (-?[0-9]+)$/);
        if (m) {
            let value = int(m[2]);
            if (m[1] == 'nic_reset_pending' && !bounded_int(value, 1)) continue;
            if (m[1] == 'o5_lost' && !bounded_int(value, 0xffffffff)) continue;
            health[m[1]] = value;
        }
        let profile = match(line, /^omci_profile: (generic|zte|huawei|unknown)$/);
        if (profile) health.omci_profile = profile[1];
    }
    let optical = {};
    let names = [ 'temperature_c', 'voltage_v', 'bias_ma', 'tx_dbm', 'rx_dbm' ];
    let raw = [ 'temperature_q8', 'vcc_100uv', 'bias_2ua', 'tx_cdbm', 'rx_cdbm' ];
    let scale = [ 256.0, 10000.0, 500.0, 100.0, 100.0 ];
    for (let i = 0; i < length(names); i++) {
        let age = runtime?.age_ms?.[i], value = runtime?.[raw[i]];
        let valid = runtime?.schema == 1 && runtime.running == 1 && runtime.error == 0 &&
            runtime.cold_configured == 1 && runtime.post_cold_configured == 1 &&
            (runtime.valid_channels & (1 << i)) && type(age) == 'int' && age >= 0 && age <= 15000 &&
            type(value) == 'int';
        if (i == 3 && !(runtime?.tx_power_01uw > 0)) valid = false;
        if (i == 4 && !(runtime?.rx_power_01uw > 0)) valid = false;
        optical[names[i]] = valid ? value / scale[i] : null;
    }
    let iptv = iptv_configuration(c);
    let optical_pending = textfile('/tmp/hg1-optics-reboot-required', 64);
    return {
        board: trim(textfile('/tmp/sysinfo/board_name', 128) || 'unknown'),
        persistent: configuration_persistent(),
        mode: network_mode(c),
        acceleration_requested: c.get('hg1', 'main', 'acceleration'),
        hardware_qualified: false,
        driver_passthrough: trim(textfile('/sys/module/rtl9602c_eth/parameters/hg1_vlan_passthrough', 16) || 'unavailable'),
        half_bridge: jsonfile('/var/run/hg1-half-bridge/status.json', 256),
        half_bridge_download_requested: c.get('network', 'wan', 'half_bridge_download_offload') == '1',
        iptv: { installed: iptv.installed, conflict: iptv.conflict },
        sip_proxy_installed: access('/etc/init.d/hg1-sip-proxy', 'x') === true,
        sip_nat_installed: access('/lib/apk/packages/kmod-hg1-sip-nat.list', 'r') === true,
        health: health,
        optical: optical,
        runtime: runtime,
        calibration: jsonfile('/var/run/hg1-optics-status.json', 2048),
        optical_pending: optical_pending != null,
        optical_pending_reason: trim(optical_pending || '') == 'service-vlan' ? 'service-vlan' : null
    };
}

// A bounded read of the existing VLAN census, never the full GPON dump.
function vlan_ranges(value) {
    if (value == 'none') return [];
    let ranges = [];
    for (let part in split(value, ',')) {
        let m = match(part, /^([0-9]{1,4})(-([0-9]{1,4}))?$/);
        if (!m || m[0] != part) return null;
        let first = int(m[1]), last = m[3] != null ? int(m[3]) : first;
        if (first > last || last > 4094 || length(ranges) >= 128) return null;
        push(ranges, { first: first, last: last });
    }
    return length(ranges) ? ranges : null;
}

// This snapshot describes the OLT's typed service graph. It does not infer
// hardware installation or traffic from registration, a VLAN census or a GEM.
function service_snapshot() {
    let input = jsonfile('/proc/gpon_services', 65536);
    if (input?.schema != 1 || type(input.available) != 'bool' ||
        type(input.compiled) != 'bool' || type(input.packet_engine_active) != 'bool' ||
        type(input.error) != 'int' || input.error > 0 || input.error < -4095) return null;
    let result = { available: input.available, compiled: input.compiled, error: input.error,
        packet_engine_active: input.packet_engine_active, graph: {}, routes: [], programs: [], filters: [], legacy: [] };
    for (let key in ['interworking_points', 'routes', 'unresolved', 'unsupported', 'conflicts', 'locked']) {
        if (!bounded_int(input.graph?.[key], 65535)) return null;
        result.graph[key] = input.graph[key];
    }
    // A failed compilation can contain a partial candidate. Never present
    // those rows as a complete set of provisioned paths.
    if (!input.available || !input.compiled || input.error != 0) {
        result.packet_engine_active = false;
        return result;
    }
    if (type(input.routes) != 'array' || length(input.routes) > 64 ||
        length(input.routes) != result.graph.routes || type(input.programs) != 'array' ||
        length(input.programs) > 4 || type(input.filters) != 'array' || length(input.filters) > 16) return null;
    let legacy = input.legacy ?? [];
    if (type(legacy) != 'array' || length(legacy) > 16) return null;
    for (let v in legacy) {
        if (!bounded_int(v.inst, 65535) || !bounded_int(v.tci, 65535) ||
            !bounded_int(v.upstream_mode, 2) || !bounded_int(v.downstream_mode, 1)) return null;
        push(result.legacy, { inst: v.inst, tci: v.tci,
            upstream_mode: v.upstream_mode, downstream_mode: v.downstream_mode });
    }
    for (let v in input.programs) {
        if (!bounded_int(v.inst, 65535) || !bounded_int(v.input_tpid, 65535) ||
            !bounded_int(v.output_tpid, 65535) || !bounded_int(v.downstream_mode, 8) ||
            type(v.rows) != 'array' || length(v.rows) > 67) return null;
        let rows = [];
        for (let row in v.rows) {
            if (type(row) != 'string' || !match(row, /^[0-9a-f]{32}$/)) return null;
            push(rows, row);
        }
        push(result.programs, { inst: v.inst, input_tpid: v.input_tpid, output_tpid: v.output_tpid,
            downstream_mode: v.downstream_mode, rows: rows });
    }
    for (let f in input.filters) {
        if (!bounded_int(f.inst, 65535) || !bounded_int(f.operation, 33) ||
            type(f.tci) != 'array' || length(f.tci) > 12) return null;
        let tci = [];
        for (let value in f.tci) { if (!bounded_int(value, 65535)) return null; push(tci, value); }
        push(result.filters, { inst: f.inst, operation: f.operation, tci: tci });
    }
    for (let r in input.routes) {
        let route = {};
        if (r.uni_class != 11 && r.uni_class != 329) return null;
        if (r.iw_class != 266 && r.iw_class != 281) return null;
        for (let key in ['uni_class', 'uni', 'ctp', 'iw_class', 'iw']) {
            if (!bounded_int(r[key], 65535)) return null;
            route[key] = r[key];
        }
        for (let key in ['gem', 'pbit_mask', 'flags', 'blocked', 'direction']) {
            let max = key == 'gem' ? 4095 : key == 'pbit_mask' ? 255 : key == 'flags' ? 127 : key == 'blocked' ? 15 : 3;
            if (!bounded_int(r[key], max) || (key == 'direction' && r[key] == 0)) return null;
            route[key] = r[key];
        }
        for (let key in ['alloc', 'bridge', 'mapper']) {
            if (r[key] != null && !bounded_int(r[key], key == 'alloc' ? 4095 : 65535)) return null;
            route[key] = r[key];
        }
        if (!bounded_int(r.installed ?? 0, 3) || ((r.installed ?? 0) & ~route.direction)) return null;
        route.installed = r.installed ?? 0;
        for (let key in ['programs', 'filters', 'legacy']) {
            let indices = key == 'legacy' ? (r.legacy ?? [null, null, null, null, null]) : r[key];
            if (type(indices) != 'array' || length(indices) != (key == 'filters' ? 2 : 5)) return null;
            route[key] = [];
            for (let index in indices) {
                if (index != null && !bounded_int(index, length(result[key]) - 1)) return null;
                push(route[key], index);
            }
        }
        for (let stage = 0; stage < 5; stage++) {
            if (route.programs[stage] != null && route.legacy[stage] != null && !(route.blocked & 1)) return null;
        }
        push(result.routes, route);
    }
    return result;
}

function overview() {
    let c = cursor(), data = status(), rules = [];
    c.foreach('hg1', 'vlan_rule', function(s) {
        if (length(rules) >= 64) return;
        let rule = {};
        for (let key in ['enabled', 'direction', 'depth', 'outer_proto', 'outer_vid', 'inner_proto', 'inner_vid',
                         'operation', 'new_vid', 'new_proto', 'new_priority', 'new_inner_vid', 'new_inner_proto', 'new_inner_priority'])
            if (type(s[key]) == 'string' && length(s[key]) <= 32) rule[key] = s[key];
        push(rules, rule);
    });
    let rendered = null, valid = false;
    // Fixed executable and arguments; configuration only enters its validated
    // numeric/enum compiler. One bounded child, no register access.
    let child = popen('/usr/sbin/hg1-vlan render', 'r');
    if (child) {
        rendered = child.read(16385);
        valid = child.close() == 0 && type(rendered) == 'string' && length(rendered) <= 16384;
    }
    let installed = textfile('/var/run/hg1-vlan.batch', 16384);
    data.translation = { rules: rules, valid: valid,
        installed: valid && installed != null && installed == rendered };
    let carrier = trim(textfile('/sys/class/net/eth0/carrier', 8) || '');
    let speed = trim(textfile('/sys/class/net/eth0/speed', 16) || '');
    data.ethernet = { carrier: carrier == '1' ? true : carrier == '0' ? false : null,
        speed: index(['10', '100', '1000', '2500', '10000'], speed) >= 0 ? int(speed) : null };
    data.policy = jsonfile('/var/run/hg1-network-status.json', 2048);
    data.services = service_snapshot();
    data.wan = { protocol: c.get('network', 'wan', 'proto'), device: c.get('network', 'wan', 'device') };
    let census = textfile('/proc/gpon_vlan', 4096);
    data.vlans = { available: census != null, provisioned: null, rx: null, tx: null };
    for (let line in split(census || '', '\n')) {
        let m = match(line, /^vlan1 (provisioned|rx|tx) ([^ ]+)( untagged ([0-9]+))?$/);
        if (!m || m[0] != line) continue;
        data.vlans[m[1]] = vlan_ranges(m[2]);
        if (m[4] != null && length(m[4]) <= 10) data.vlans[m[1] + '_untagged'] = int(m[4]);
    }
    return data;
}

const telemetry_keys = split('ENABLED TRANSPORT HOST PORT RUTA SN POLL HEARTBEAT MIN_GAP TIMEOUT FIELD_MAP GROUP1 GROUP2 GROUP3 MQTT_HOST MQTT_PORT MQTT_CLIENT MQTT_USER MQTT_PASS MQTT_QOS MQTT_KEEPALIVE MQTT_RETAIN TOPIC_MODE STREAM_MAP TOPIC_SINGLE TOPIC_SNAPSHOT TOPIC_ALARM_STATE TOPIC_ALARM_EVENT TOPIC_AVAILABILITY TOPIC_INVENTORY', ' ');

function telemetry_get() {
    let values = {};
    for (let line in split(textfile('/etc/ont/telemetry.conf', 4096) || '', '\n')) {
        let m = match(line, /^([A-Z0-9_]+)=(.*)$/);
        if (m && index(telemetry_keys, m[1]) >= 0) values[m[1]] = m[2];
    }
    return { values: values };
}

function telemetry_valid(key, value) {
    if (match(value, /[^\x20-\x7e]/) || length(value) > 127) return false;
    if (key == 'ENABLED' || key == 'MQTT_RETAIN' || key == 'MQTT_QOS') return value == '0' || value == '1';
    if (key == 'TRANSPORT') return value == 'http' || value == 'mqtt';
    if (key == 'TOPIC_MODE') return value == 'single' || value == 'separate';
    if (key == 'FIELD_MAP') return match(value, /^([0-4]{20}|[0-4]{25}|[0-4]{69})$/) != null;
    if (key == 'STREAM_MAP') return match(value, /^[01]{5}$/) != null && index(value, '1') >= 0;
    if (match(key, /^GROUP[123]$/)) return match(value, /^[A-Za-z_][A-Za-z0-9_-]{0,23}$/) != null;
    if (key == 'HOST') {
        if (!match(value, /^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$/)) return false;
        let octets = split(value, '.');
        for (let v in octets) if (length(v) > 3 || int(v) > 255) return false;
        return int(octets[0]) > 0 && int(octets[0]) < 224;
    }
    if (key == 'MQTT_HOST') return length(value) > 0 && length(value) < 64 && match(value, /^[A-Za-z0-9][A-Za-z0-9.-]*$/) != null;
    if (key == 'RUTA') return length(value) > 0 && length(value) < 96 && substr(value, 0, 1) == '/' && index(value, ' ') < 0;
    if (key == 'PORT' || key == 'MQTT_PORT' || key == 'POLL' || key == 'HEARTBEAT' || key == 'MQTT_KEEPALIVE' || key == 'MIN_GAP' || key == 'TIMEOUT') {
        let min = key == 'MQTT_KEEPALIVE' ? 15 : key == 'MIN_GAP' ? 0 : 1;
        let max = key == 'PORT' || key == 'MQTT_PORT' ? 65535 : key == 'HEARTBEAT' ? 86400 : 3600;
        return match(value, /^[0-9]+$/) != null && int(value) >= min && int(value) <= max;
    }
    if (key == 'SN') return length(value) <= 63 && !match(value, /["'`$;|&<>\\]/);
    if (key == 'MQTT_CLIENT' || key == 'MQTT_USER' || key == 'MQTT_PASS') return length(value) <= 63;
    if (match(key, /^TOPIC_/)) {
        if (!length(value) || match(value, /[+#]/)) return false;
        return !match(replace(value, /\{(station_id|hostname|kind)\}/g, ''), /[{}]/);
    }
    return false;
}

function telemetry_set(req) {
    let text = req.args.text, seen = {};
    if (type(text) != 'string' || length(text) > 4096) return { ok: false, error: 'Invalid telemetry size' };
    for (let line in split(text, '\n')) {
        if (!length(line)) continue;
        let m = match(line, /^([A-Z0-9_]+)=(.*)$/);
        if (!m || index(telemetry_keys, m[1]) < 0 || seen[m[1]] || !telemetry_valid(m[1], m[2]))
            return { ok: false, error: 'Invalid or repeated telemetry field' };
        seen[m[1]] = true;
    }
    if (!seen.ENABLED || !seen.TRANSPORT) return { ok: false, error: 'Missing telemetry control fields' };
    const path = '/etc/ont/telemetry.conf', temporary = '/etc/ont/telemetry.conf.luci';
    unlink(temporary);
    let file = open(temporary, 'w', 0600);
    if (!file) return { ok: false, error: 'Cannot create telemetry configuration' };
    let written = file.write(text) == length(text) && file.flush();
    let closed = file.close();
    if (!written || !closed || !chmod(temporary, 0600) || !rename(temporary, path)) {
        unlink(temporary);
        return { ok: false, error: 'Cannot save telemetry configuration' };
    }
    let sync = popen('/bin/sync', 'r');
    if (!sync || sync.close() != 0) return { ok: false, error: 'Cannot confirm telemetry persistence' };
    unlink('/tmp/.st_gpon_diag');
    return { ok: true };
}

function optical_recover(req) {
    let action = popen('/etc/init.d/gpon_provision recover 2>/dev/null', 'r');
    if (!action) return { ok: false, error: 'Cannot request optical recovery' };
    action.read(1024);
    return action.close() == 0 ? { ok: true } :
        { ok: false, error: 'Recovery was refused or failed. Check the optical status and saved settings.' };
}

return { hg1: { vlan_ownership: { args: { sections: [] }, call: vlan_ownership }, identity_defaults: { call: identity_defaults }, status: { call: status }, overview: { call: overview }, telemetry_get: { call: telemetry_get },
    telemetry_set: { args: { text: '' }, call: telemetry_set }, optical_recover: { call: optical_recover } } };
