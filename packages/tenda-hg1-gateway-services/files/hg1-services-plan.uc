#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { cursor } from 'uci';
import { iptv_configuration } from 'hg1_iptv';

const config = cursor();
const plan = [];
const voice_table = '10400';
const iptv_table = '10401';

function flag(value, label) {
    if (value == '1' || value == '0')
        return value;
    die('Invalid ' + label + '\n');
}

function vlan(value, label) {
    if (type(value) != 'string' || match(value, /^[0-9]{1,4}$/)?.[0] != value ||
        int(value) < 1 || int(value) > 4094)
        die('Invalid ' + label + '\n');
    return 'gpon0.' + int(value);
}

function ipv4(value, prefix, label) {
    if (type(value) != 'string')
        die('Missing ' + label + '\n');
    let parts = split(value, '/');
    let octets = split(parts[0], '.');
    if (length(octets) != 4 || length(parts) != (prefix ? 2 : 1))
        die('Invalid ' + label + '\n');
    for (let part in octets)
        if (match(part, /^(0|[1-9][0-9]{0,2})$/)?.[0] != part || int(part) > 255)
            die('Invalid ' + label + '\n');
    if (prefix && (match(parts[1], /^[1-9][0-9]?$/)?.[0] != parts[1] || int(parts[1]) > 32))
        die('Invalid ' + label + ' prefix length\n');
    return value;
}

function section(package, id, kind, options) {
    let key = package + '.' + id;
    push(plan, 'set ' + key + '=' + kind);
    for (let option in options)
        push(plan, 'set ' + key + '.' + option + '=' + options[option]);
}

function remove(package, id) {
    if (config.get(package, id))
        push(plan, 'delete ' + package + '.' + id);
}

function ip_interface(id, dev, profile, table) {
    if (index(['dhcp', 'static'], profile.proto) < 0)
        die('Invalid ' + id + ' address method\n');
    let values = { device: dev, proto: profile.proto, ip4table: table,
        peerdns: '0', delegate: '0' };
    if (profile.proto == 'static') {
        values.ipaddr = ipv4(profile.address, true, id + ' address');
        if (profile.gateway)
            values.gateway = ipv4(profile.gateway, false, id + ' gateway');
    }
    section('network', id, 'interface', values);
}

function zone(id, name, net, options) {
    section('firewall', id, 'zone', {
        name, network: net, input: 'REJECT', output: 'ACCEPT', forward: 'REJECT',
        ...options
    });
}

function allow_dhcp(id, zone_name) {
    section('firewall', id, 'rule', {
        name: 'Allow-' + zone_name + '-DHCP', src: zone_name,
        proto: 'udp', src_port: 67, dest_port: 68, family: 'ipv4', target: 'ACCEPT'
    });
}

function voice_service(profile, dev) {
    let prefixes = profile.route ?? [];
    if (type(prefixes) != 'array' || !length(prefixes) || length(prefixes) > 16)
        die('Enter between one and sixteen IPv4 voice destinations\n');
    for (let index, prefix in prefixes) {
        prefix = ipv4(prefix, true, 'voice destination');
        if (index && length(filter(slice(prefixes, 0, index), p => p == prefix)))
            die('Duplicate voice destination\n');
        section('network', 'hg1_voice_route_' + index, 'rule', {
            dest: prefix, lookup: voice_table, priority: 12000 + 2 * index
        });
        section('network', 'hg1_voice_guard_' + index, 'rule', {
            dest: prefix, action: 'unreachable', priority: 12001 + 2 * index
        });
    }
    ip_interface('hg1_voice', dev, profile, voice_table);
    zone('hg1_voice', 'hg1voice', 'hg1_voice',
        { masq: flag(profile.masq ?? '1', 'voice masquerading') });
    allow_dhcp('hg1_voice_dhcp', 'hg1voice');
    section('firewall', 'hg1_lan_voice', 'forwarding', { src: 'lan', dest: 'hg1voice' });
}

function iptv_service(profile, membership, data) {
    section('network', 'hg1_iptv_link', 'device', {
        name: 'br-hg1-iptv', type: 'bridge', ports: membership, multicast_snooping: '0'
    });
    ip_interface('hg1_iptv', 'br-hg1-iptv', profile, iptv_table);
    if (data != membership) {
        section('network', 'hg1_iptv_data', 'interface', { device: data, proto: 'none', delegate: '0' });
        zone('hg1_iptv_data', 'hg1iptvdata', 'hg1_iptv_data', { input: 'DROP', output: 'DROP' });
    }
    zone('hg1_iptv', 'hg1iptv', 'hg1_iptv', {});
    allow_dhcp('hg1_iptv_dhcp', 'hg1iptv');
    section('firewall', 'hg1_iptv_igmp', 'rule', {
        name: 'Allow-IPTV-membership', src: 'hg1iptv', proto: 'igmp', family: 'ipv4', target: 'ACCEPT'
    });
    section('firewall', 'hg1_iptv_streams', 'rule', {
        name: 'Route-IPTV-streams', src: 'hg1iptv', dest: 'lan', proto: 'udp',
        dest_ip: '224.0.0.0/4', family: 'ipv4', target: 'ACCEPT'
    });
}

for (let id in ['hg1_voice', 'hg1_iptv', 'hg1_iptv_link', 'hg1_iptv_data'])
    remove('network', id);
for (let index = 0; index < 16; index++) {
    remove('network', 'hg1_voice_route_' + index);
    remove('network', 'hg1_voice_guard_' + index);
}
for (let id in ['hg1_voice', 'hg1_voice_dhcp', 'hg1_lan_voice', 'hg1_iptv', 'hg1_iptv_data',
                'hg1_iptv_dhcp', 'hg1_iptv_igmp', 'hg1_iptv_streams'])
    remove('firewall', id);

if (ARGV[0] == 'router') {
    let voice = config.get_all('hg1_services', 'voice') ?? {};
    let iptv = iptv_configuration(config).profile;
    let wan = config.get_all('network', 'wan') ?? {};
    let internet = wan.proto != 'none' ? wan.device ?? 'gpon0' : null;
    let voice_dev, membership, data;
    if (flag(voice.enabled ?? '0', 'voice enable') == '1')
        voice_dev = vlan(voice.vid, 'voice VLAN');
    if (flag(iptv.enabled ?? '0', 'IPTV enable') == '1') {
        membership = vlan(iptv.membership_vid, 'IGMP membership VLAN');
        data = vlan(iptv.data_vid || iptv.membership_vid, 'multicast data VLAN');
    }
    if ((internet && (voice_dev == internet || membership == internet || data == internet)) ||
        (voice_dev && (voice_dev == membership || voice_dev == data)))
        die('Voice and IPTV VLANs must use distinct interfaces from the Internet WAN\n');
    if (voice_dev) voice_service(voice, voice_dev);
    if (membership) iptv_service(iptv, membership, data);
}
if (length(plan)) print(join('\n', plan) + '\n');
