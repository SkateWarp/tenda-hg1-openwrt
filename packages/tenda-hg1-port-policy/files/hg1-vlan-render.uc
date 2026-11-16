#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-only
// Only validated numeric fields and fixed enum tokens enter the tc batch.
'use strict';
import { cursor } from 'uci';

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
function compile(rules) {
    let lines = [], hooks = {}, count = 0;
    for (let r in rules) {
        if (choice(r.enabled ?? '1', ['0', '1'], 'enabled') == '0') continue;
        if (++count > 32) die('At most 32 VLAN rules are supported\n');
        let hook = choice(r.direction, ['downstream', 'upstream'], 'direction') == 'downstream' ? 'ingress' : 'egress';
        let destination = choice(r.destination ?? 'any', ['any', 'ipv4_multicast', 'ipv6_multicast'], 'destination');
        let depth = number(r.depth, 2, 'tag count');
        let op = choice(r.operation, ['retag_outer', 'pop_outer', 'retag_inner', 'pop_retag_inner', 'push_outer'], 'operation');
        if ((!depth && op != 'push_outer') || (depth == 2 && op == 'push_outer') ||
            (depth != 2 && (op == 'retag_inner' || op == 'pop_retag_inner')))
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
        let target = op != 'pop_outer' ? number(r.new_vid, 4094, 'new VID') : 0;
        let actions;
        if (op == 'retag_outer') actions = 'vlan modify protocol ' + proto + ' id ' + target + ' pass';
        else if (op == 'pop_outer') actions = 'vlan pop pass';
        else if (op == 'pop_retag_inner') actions = 'vlan pop pipe action vlan modify protocol ' + inner_proto + ' id ' + target + ' pass';
        else if (op == 'retag_inner') {
            // Normalize only the outer tag into skb metadata. The retained
            // inner TCI then has a fixed MAC-relative offset on RX and TX.
            actions = 'vlan modify protocol ' + proto + ' id ' + outer +
                ' pipe action pedit ex munge eth vlan_tci set ' + target + ' retain 0x0fff pass';
        } else {
            let push_proto = choice(r.new_proto ?? '802.1ad', ['802.1Q', '802.1ad'], 'new protocol');
            let priority = number(r.new_priority ?? '0', 7, 'new priority');
            actions = 'vlan push protocol ' + push_proto + ' id ' + target + ' priority ' + priority + ' pass';
        }
        push(lines, 'filter add dev gpon0 ' + hook + ' chain 4094 pref ' + (100 + count) +
            ' protocol ' + proto + ' flower skip_hw' + match_args + ' action ' + actions);
        hooks[hook] = true;
    }
    for (let hook in ['ingress', 'egress']) {
        if (hooks[hook]) push(lines, 'filter add dev gpon0 ' + hook +
            ' pref 49152 handle 1 protocol all matchall skip_hw action goto chain 4094');
    }
    return { count: count, batch: length(lines) ? join('\n', lines) + '\n' : '' };
}
let rules = [];
cursor().foreach('hg1', 'vlan_rule', r => push(rules, r));
let plan = compile(rules);
if (ARGV[0] == 'count') print(plan.count + '\n');
else if (ARGV[0] == 'render') print(plan.batch);
else die('Expected count or render\n');
