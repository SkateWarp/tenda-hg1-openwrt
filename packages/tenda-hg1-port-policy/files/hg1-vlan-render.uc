#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-only
// Only validated numeric fields and fixed enum tokens enter the tc batch.
'use strict';
import { cursor } from 'uci';
import { iptv_configuration } from 'hg1_iptv';
import { network_mode } from 'hg1_network';

const multicast_mac = {
    ipv4_multicast: '01:00:5e:00:00:00/ff:ff:ff:80:00:00',
    ipv6_multicast: '33:33:00:00:00:00/ff:ff:00:00:00:00',
};

function number(value, max, field) {
    if (type(value) != 'string' || match(value, /^[0-9]{1,4}$/)?.[0] != value || int(value) > max)
        die('Invalid VLAN ' + field + '\n');
    return int(value);
}
function choice(value, choices, field) {
    if (index(choices, value) < 0) die('Invalid VLAN ' + field + '\n');
    return value;
}
function bridge_vlans(config) {
    if (network_mode(config) != 'router') return [];
    let values = config.get('hg1', 'main', 'bridge_vlan') ?? [];
    if (type(values) != 'array' || length(values) > 32)
        die('Enter up to 32 directly bridged VLANs\n');
    if (!length(values)) return [];

    let routed = {}, aliases = {};
    function device_vid(device) {
        let parts = match(device ?? '', /^(gpon0|eth0|br-lan)\.([0-9]{1,4})(\.[0-9]{1,4})*$/);
        return parts ? int(parts[2]) : aliases[device];
    }
    config.foreach('network', 'device', d => {
        if (index(['8021q', '8021ad'], d.type) < 0 || !d.name) return;
        if (index(['gpon0', 'eth0', 'br-lan'], d.ifname) >= 0) aliases[d.name] = int(d.vid);
    });
    config.foreach('network', 'interface', i => {
        let name = i['.name'];
        if (index(['hg1_voice', 'hg1_iptv', 'hg1_iptv_data', 'hg1_direct'], name) >= 0 ||
            (name != 'wan' && i.disabled == '1') || i.proto == 'none') return;
        let vid = device_vid(i.device);
        if (vid) routed[vid] = name;
    });
    let voice = config.get_all('hg1_services', 'voice') ?? {};
    let iptv = iptv_configuration(config).profile;
    if (voice.enabled == '1') routed[number(voice.vid, 4094, 'voice VID')] = 'Voice';
    if (iptv.enabled == '1') {
        routed[number(iptv.membership_vid, 4094, 'membership VID')] = 'IPTV membership';
        routed[number(iptv.data_vid || iptv.membership_vid, 4094, 'multicast data VID')] = 'IPTV data';
    }

    let vids = [];
    for (let value in values) {
        let vid = number(value, 4094, 'direct bridge VID');
        if (!vid) die('A direct bridge requires a tagged VLAN\n');
        if (index(vids, vid) >= 0) die('VLAN ' + vid + ' is listed more than once\n');
        if (routed[vid]) die('VLAN ' + vid + ' is already assigned to ' + routed[vid] + '\n');
        push(vids, vid);
    }
    return vids;
}

function compile(rules, bridges) {
    let lines = [], hooks = {}, count = 0;
    if (length(bridges)) {
        // The two-port bridge matches the outer VID after ingress translation.
        // Redirect the original Ethernet frame without stripping its VLAN tags.
        for (let dev in ['gpon0', 'eth0']) {
            let peer = dev == 'gpon0' ? 'eth0' : 'gpon0';
            let priority = 100;
            for (let vid in bridges)
                for (let protocol in ['802.1Q', '802.1ad'])
                    push(lines, 'filter add dev ' + dev + ' ingress chain 4093 pref ' + priority++ +
                        ' protocol ' + protocol + ' flower skip_hw vlan_id ' + vid +
                        ' action mirred egress redirect dev ' + peer);
        }
        push(lines, 'filter add dev eth0 ingress pref 49152 handle 1 protocol all matchall skip_hw action goto chain 4093');
    }
    for (let r in rules) {
        if (choice(r.enabled ?? '1', ['0', '1'], 'enabled') == '0') continue;
        if (++count > 32) die('At most 32 VLAN rules are supported\n');
        let hook = choice(r.direction, ['downstream', 'upstream'], 'direction') == 'downstream' ? 'ingress' : 'egress';
        let destination = choice(r.destination ?? 'any', ['any', 'ipv4_multicast', 'ipv6_multicast'], 'destination');
        let depth = number(r.depth, 2, 'tag count');
        let op = choice(r.operation, ['retag_outer', 'pop_outer', 'pop_all', 'retag_inner', 'pop_retag_inner', 'push_outer', 'push_qinq'], 'operation');
        if ((!depth && op != 'push_outer' && op != 'push_qinq') || (depth == 2 && op == 'push_outer') ||
            (depth && op == 'push_qinq') ||
            (depth != 2 && index(['pop_all', 'retag_inner', 'pop_retag_inner'], op) >= 0))
            die('VLAN operation does not match the selected tag count\n');
        let proto = depth ? choice(r.outer_proto ?? '802.1Q', ['802.1Q', '802.1ad'], 'outer protocol') : 'all';
        let outer = depth ? number(r.outer_vid, 4094, 'outer VID') : 0;
        let inner_proto = depth == 2 ? choice(r.inner_proto ?? '802.1Q', ['802.1Q', '802.1ad'], 'inner protocol') : '';
        let match_args = ' num_of_vlans ' + depth;
        if (destination != 'any') match_args += ' dst_mac ' + multicast_mac[destination];
        if (depth) match_args += ' vlan_id ' + outer;
        if (depth == 2) {
            match_args += ' vlan_ethtype ' + inner_proto;
            if (r.inner_vid != null && r.inner_vid != '') match_args += ' cvlan_id ' + number(r.inner_vid, 4094, 'inner VID');
        }
        let target = index(['pop_outer', 'pop_all'], op) < 0 ? number(r.new_vid, 4094, 'new VID') : 0;
        let actions;
        if (op == 'retag_outer') actions = 'vlan modify protocol ' + proto + ' id ' + target;
        else if (op == 'pop_outer') actions = 'vlan pop';
        else if (op == 'pop_all') actions = 'vlan pop pipe action vlan pop';
        else if (op == 'pop_retag_inner') actions = 'vlan pop pipe action vlan modify protocol ' + inner_proto + ' id ' + target;
        else if (op == 'retag_inner') {
            // Normalize only the outer tag into skb metadata. The retained
            // inner TCI then has a fixed MAC-relative offset on RX and TX.
            actions = 'vlan modify protocol ' + proto + ' id ' + outer +
                ' pipe action pedit ex munge eth vlan_tci set ' + target + ' retain 0x0fff';
        } else {
            let push_proto = choice(r.new_proto ?? '802.1ad', ['802.1Q', '802.1ad'], 'new protocol');
            let priority = number(r.new_priority ?? '0', 7, 'new priority');
            actions = 'vlan push protocol ' + push_proto + ' id ' + target + ' priority ' + priority;
            if (op == 'push_qinq') {
                let customer_proto = choice(r.new_inner_proto ?? '802.1Q', ['802.1Q', '802.1ad'], 'new inner protocol');
                let customer_vid = number(r.new_inner_vid, 4094, 'new inner VID');
                let customer_priority = number(r.new_inner_priority ?? '0', 7, 'new inner priority');
                actions = 'vlan push protocol ' + customer_proto + ' id ' + customer_vid +
                    ' priority ' + customer_priority + ' pipe action ' + actions;
            }
        }
        push(lines, 'filter add dev gpon0 ' + hook + ' chain 4094 pref ' + (100 + count) +
            ' protocol ' + proto + ' flower skip_hw' + match_args + ' action ' + actions +
            (hook == 'ingress' && length(bridges) ? ' pipe action goto chain 4093' : ' pass'));
        hooks[hook] = true;
    }
    if (length(bridges)) {
        push(lines, 'filter add dev gpon0 ingress chain 4094 pref 500 protocol all matchall skip_hw action goto chain 4093');
        hooks.ingress = true;
    }
    for (let hook in ['ingress', 'egress']) {
        if (hooks[hook]) push(lines, 'filter add dev gpon0 ' + hook +
            ' pref 49152 handle 1 protocol all matchall skip_hw action goto chain 4094');
    }
    return { count: count, batch: length(lines) ? join('\n', lines) + '\n' : '' };
}
const config = cursor();
let rules = [];
config.foreach('hg1', 'vlan_rule', r => push(rules, r));
let bridges = bridge_vlans(config);
let plan = compile(rules, bridges);
if (ARGV[0] == 'count') print(plan.count + '\n');
else if (ARGV[0] == 'bridges') print(length(bridges) + '\n');
else if (ARGV[0] == 'render') print(plan.batch);
else die('Expected count, bridges or render\n');
