#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { popen, readfile, writefile, rename, unlink } from 'fs';

// Call under the IPTV filter lock. Cookies distinguish new filters at the same
// preference from rules belonging to another service. The earlier package left
// a device/ifindex receipt and used the same classifier and actions untagged.
// Split profiles accept IGMP on the membership link and streams on the data
// link. Separate receipts allow the same VLAN to change roles during reload.
const guard = (ARGV[0] == 'membership' || ARGV[0] == 'data-control') ? shift(ARGV) : null;
const receipt = '/var/run/hg1-iptv-filter' + (guard ? '-' + guard : '');
const control = 'br-hg1-iptv';
const rules = guard ? [{
    hook: 'ingress', pref: guard == 'membership' ? 26098 : 26099, proto: 'ip', kind: 'flower',
    cookie: guard == 'membership' ? '4950545604' : '4950545605'
}] : [
    { hook: 'egress', pref: 26101, proto: 'all', kind: 'matchall', cookie: '4950545601' },
    { hook: 'ingress', pref: 26101, proto: 'all', kind: 'matchall', cookie: '4950545602' },
    { hook: 'ingress', pref: 26100, proto: 'ip', kind: 'flower', cookie: '4950545603' }
];

function fail(message) {
    warn('IPTV: ' + message + '\n');
    exit(1);
}

function tc(args, as_json) {
    let cmd = popen('tc ' + (as_json ? '-j ' : '') + args, 'r');
    if (!cmd) fail('Could not run tc');
    let out = cmd.read('all');
    if (cmd.close() != 0) fail('tc failed: ' + args);
    if (!as_json) return;
    let rows = json(out);
    if (type(rows) != 'array') fail('Unexpected tc response: ' + args);
    return rows;
}

function index_of(dev) {
    if (!match(dev, /^gpon0\.[1-9][0-9]{0,3}$/) || int(substr(dev, 6)) > 4094)
        fail('Invalid data VLAN device');
    let raw = readfile('/sys/class/net/' + dev + '/ifindex');
    return raw == null ? null : trim(raw);
}

function bridge_index() {
    let base = '/sys/class/net/' + control;
    if (readfile(base + '/bridge/stp_state') == null) return null;
    let raw = readfile(base + '/ifindex');
    return raw == null ? null : trim(raw);
}

function has_clsact(dev) {
    for (let q in tc('qdisc show dev ' + dev, true))
        if (q.kind == 'clsact' && q.handle == 'ffff:' && q.parent == 'ffff:fff1') {
            if (q.ingress_block || q.egress_block) fail('Shared data VLAN classifier block');
            return true;
        }
    return false;
}

function filter_state(rule, rows, claim, legacy, single_redirect) {
    let found = false, detached = false;
    for (let row in rows) {
        if (row.chain != 0 || row.pref != rule.pref) continue;
        if (row.kind != rule.kind || row.protocol != rule.proto) return 'foreign';
        let o = row.options;
        if (!o) continue; // tc also reports the classifier header.
        let a = o.actions?.[0];
        if (!claim || found || o.handle != 1 || !o.skip_hw || o.skip_sw ||
            o.classid != null || length(o.actions) != 1 || a?.order != 1 ||
            (a.cookie != rule.cookie && !(!guard && legacy && a.cookie == null)))
            return 'foreign';
        if (guard) {
            let k = o.keys || {};
            let membership = guard == 'membership';
            if (k.eth_type != 'ipv4' || k.ip_proto != (membership ? 'udp' : '0x02') ||
                length(keys(k)) != (membership ? 3 : 2) ||
                (membership && k.dst_ip != '224.0.0.0/4')) return 'foreign';
        }
        if (guard || rule.kind == 'matchall') {
            if (a.kind != 'gact' || a.control_action?.type != 'drop' ||
                (a.prob != null && a.prob.random_type != 'none')) return 'foreign';
        } else {
            if (length(keys(o.keys || {})) != 2 || o.keys.eth_type != 'ipv4' ||
                o.keys.dst_ip != '224.0.0.0/4' || a.kind != 'mirred' ||
                a.mirred_action != 'redirect' || a.direction != 'ingress' ||
                a.control_action?.type != 'stolen') return 'foreign';
            if (single_redirect && (a.bind != 1 || a.to_blockid != null)) return 'foreign';
            if (a.to_dev != control) {
                // Unregistering the target leaves the bound action and its
                // private cookie in the data device, with a wildcard target.
                if (a.to_dev != '*' || legacy || a.cookie != rule.cookie ||
                    a.bind != 1 || a.to_blockid != null) return 'foreign';
                detached = true;
            }
        }
        found = true;
    }
    return detached ? 'detached' : (found ? 'owned' : 'missing');
}

function inspect(dev, claim, legacy) {
    let filters = {
        ingress: tc('filter show dev ' + dev + ' ingress', true),
        egress: tc('filter show dev ' + dev + ' egress', true)
    };
    return map(rules, (r) => filter_state(r, filters[r.hook], claim, legacy));
}

function spec(dev, rule) {
    return 'dev ' + dev + ' ' + rule.hook + ' pref ' + rule.pref +
        ' protocol ' + rule.proto + ' handle 1 ' + rule.kind;
}

function release(saved, path) {
    let dev = saved[1];
    if (index_of(dev) == saved[2] && has_clsact(dev)) {
        let states = inspect(dev, true, !saved[3]);
        // Remove the redirect first, then the drop guards. Leave clsact in place
        // because the qdisc may contain filters installed by another service.
        for (let i = length(rules) - 1; i >= 0; i--) {
            if (states[i] == 'owned' || states[i] == 'detached') {
                if (index_of(dev) != saved[2]) break;
                if (states[i] == 'detached' && inspect(dev, true, !saved[3])[i] != 'detached')
                    fail('Detached redirect changed during removal');
                tc('filter del ' + spec(dev, rules[i]));
            } else if (states[i] == 'foreign') {
                warn('IPTV: Leaving foreign filter at ' + spec(dev, rules[i]) + '\n');
            }
        }
    }
    if (!unlink(path)) fail('Could not retire filter receipt');
}

function read_receipt(path) {
    let text = readfile(path);
    if (text == null) return null;
    let record = match(trim(text), /^(gpon0\.[1-9][0-9]{0,3}) ([1-9][0-9]*)( v2)?$/);
    if (!record) fail('Invalid filter receipt');
    return record;
}

function record_claim(path, dev, index) {
    if (!writefile(path + '.new', dev + ' ' + index + ' v2\n') ||
        !rename(path + '.new', path)) fail('Could not record filter ownership');
}

const pending_path = receipt + '.pending';
let current = read_receipt(receipt), pending = read_receipt(pending_path);
if (ARGV[0] == 'remove') {
    if (pending) release(pending, pending_path);
    if (current) release(current, receipt);
    exit(0);
}
if (ARGV[0] != 'apply' || length(ARGV) != 2) fail('Expected a data VLAN device');
let dev = ARGV[1], index = index_of(dev);
if (!index) fail('Data VLAN is unavailable');
if (!current && pending) {
    // Resume after removal of the old filters but before receipt promotion.
    if (!rename(pending_path, receipt)) fail('Could not recover filter receipt');
    current = pending;
    pending = null;
}
let moving = current && (current[1] != dev || current[2] != index);
let claim = moving ? pending : current;
if (claim && (claim[1] != dev || claim[2] != index)) claim = null;
if (!has_clsact(dev))
    tc('qdisc add dev ' + dev + ' clsact');
let states = inspect(dev, !!claim, claim && !claim[3]);
for (let i = 0; i < length(rules); i++)
    if (states[i] == 'foreign') fail('Filter already in use at ' + spec(dev, rules[i]));
if (!claim) {
    if (moving && pending) release(pending, pending_path);
    record_claim(moving ? pending_path : receipt, dev, index);
}
for (let i = 0; i < length(rules); i++) {
    if (states[i] == 'owned') continue;
    if (index_of(dev) != index) fail('Data VLAN changed during setup');
    let rule = rules[i];
    let target;
    if (states[i] == 'detached') {
        target = bridge_index();
        let live = inspect(dev, true, false);
        if (!target || index_of(dev) != index || live[i] != 'detached' ||
            live[0] != 'owned' || live[1] != 'owned')
            fail('Multicast bridge or data guards changed during reattachment');
        tc('filter del ' + spec(dev, rule));
    }
    let action = ' skip_hw action drop';
    if (guard == 'membership')
        action = ' skip_hw ip_proto udp dst_ip 224.0.0.0/4 action drop';
    else if (guard == 'data-control')
        action = ' skip_hw ip_proto 0x02 action drop';
    else if (rule.kind == 'flower')
        action = ' skip_hw dst_ip 224.0.0.0/4 action mirred ingress redirect dev ' + control;
    // Exclusive add cannot displace another writer. Keep installed guards if
    // a later operation fails; a subsequent apply can complete the same set.
    tc('filter add ' + spec(dev, rule) + action + ' cookie ' + rule.cookie);
    if (target && (bridge_index() != target || index_of(dev) != index)) {
        // The exclusive add may have resolved a replacement bridge by name.
        // Keep the guards and the receipt so the next apply can retry.
        if (index_of(dev) == index && has_clsact(dev)) {
            let rows = tc('filter show dev ' + dev + ' ingress', true);
            let state = filter_state(rule, rows, true, false, true);
            if ((state == 'owned' || state == 'detached') && index_of(dev) == index)
                tc('filter del ' + spec(dev, rule));
        }
        fail('Multicast bridge changed during reattachment');
    }
}


// Preserve the old guards until the new VLAN has both guards and its redirect.
if (moving) {
    release(current, receipt);
    if (!rename(pending_path, receipt)) fail('Could not promote filter receipt');
} else if (pending) {
    release(pending, pending_path);
}
