#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { cursor } from 'uci';
import { iptv_configuration } from 'hg1_iptv';
import { vlan_device_resolver, wan_service_vlans } from 'hg1_network';
import { ipv4, voice_sip } from 'hg1_sip';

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
    let sip = voice_sip(profile, config.get('network', 'lan', 'ipaddr'));
    let saved = profile.route ?? [];
    if (type(saved) != 'array' || length(saved) > 16 ||
        (!length(saved) && !sip && index(['proxy', 'nat'], profile.sip_mode) < 0))
        die('Enter between one and sixteen IPv4 voice destinations\n');
    if (!length(saved) && !sip)
        return;
    let prefixes = [];
    for (let entry in saved) {
        let prefix = ipv4(entry, true, 'voice destination');
        if (index(prefixes, prefix) >= 0)
            die('Duplicate voice destination\n');
        push(prefixes, prefix);
    }
    if (sip)
        for (let prefix in [sip.server + '/32', sip.media])
            if (index(prefixes, prefix) < 0) push(prefixes, prefix);
    for (let index, prefix in prefixes) {
        section('network', 'hg1_voice_route_' + index, 'rule', {
            dest: prefix, lookup: voice_table, priority: 12000 + 2 * index
        });
        section('network', 'hg1_voice_guard_' + index, 'rule', {
            dest: prefix, action: 'unreachable', priority: 12001 + 2 * index
        });
    }
    ip_interface('hg1_voice', dev, profile, voice_table);
    zone('hg1_voice', 'hg1voice', 'hg1_voice',
        { masq: sip?.mode == 'nat' ? '1' : flag(profile.masq ?? '1', 'voice masquerading') });
    allow_dhcp('hg1_voice_dhcp', 'hg1voice');
    section('firewall', 'hg1_lan_voice', 'forwarding', { src: 'lan', dest: 'hg1voice' });
    if (sip?.mode == 'proxy') {
        section('firewall', 'hg1_sip_signal', 'rule', {
            name: 'SIP-from-registrar', src: 'hg1voice', src_ip: sip.server + '/32',
            proto: 'udp', dest_port: sip.listen, family: 'ipv4', target: 'ACCEPT'
        });
        section('firewall', 'hg1_sip_media', 'rule', {
            name: 'RTP-from-voice-network', src: 'hg1voice', src_ip: sip.media,
            proto: 'udp', dest_port: sip.rtp_min + '-' + sip.rtp_max, family: 'ipv4', target: 'ACCEPT'
        });
    }
    if (sip?.mode == 'nat') {
        section('firewall', 'hg1_sip_dnat', 'redirect', {
            name: 'SIP-to-registrar', src: 'lan', src_ip: sip.client + '/32',
            src_dip: sip.lan, src_dport: sip.listen, dest: 'hg1voice',
            dest_ip: sip.server, dest_port: sip.registrar, proto: 'udp',
            family: 'ipv4', target: 'DNAT', reflection: '0'
        });
        // The fw4 helper chain sees the registrar address and port after DNAT.
        section('firewall', 'hg1_sip_helper', 'rule', {
            name: 'SIP-for-configured-client', src: 'lan', src_ip: sip.client + '/32',
            dest_ip: sip.server + '/32', dest_port: sip.registrar, proto: 'udp',
            family: 'ipv4', target: 'HELPER', set_helper: 'sip'
        });
    }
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
for (let index = 0; index < 18; index++) {
    remove('network', 'hg1_voice_route_' + index);
    remove('network', 'hg1_voice_guard_' + index);
}
for (let id in ['hg1_voice', 'hg1_voice_dhcp', 'hg1_lan_voice', 'hg1_sip_signal', 'hg1_sip_media',
                'hg1_sip_dnat', 'hg1_sip_helper',
                'hg1_iptv', 'hg1_iptv_data',
                'hg1_iptv_dhcp', 'hg1_iptv_igmp', 'hg1_iptv_streams'])
    remove('firewall', id);

if (ARGV[0] == 'router') {
    let voice = config.get_all('hg1_services', 'voice') ?? {};
    let resolve = vlan_device_resolver(config);
    let iptv = iptv_configuration(config, resolve).profile;
    let reserved = wan_service_vlans(config, resolve);
    let voice_dev, membership, data;
    if (flag(voice.enabled ?? '0', 'voice enable') == '1')
        voice_dev = vlan(voice.vid, 'voice VLAN');
    if (flag(iptv.enabled ?? '0', 'IPTV enable') == '1') {
        membership = vlan(iptv.membership_vid, 'IGMP membership VLAN');
        data = vlan(iptv.data_vid || iptv.membership_vid, 'multicast data VLAN');
    }
    if ((voice_dev && int(voice.vid) == reserved.voice) ||
        (membership && (int(iptv.membership_vid) == reserved.iptv || int(iptv.data_vid || iptv.membership_vid) == reserved.iptv)) ||
        (voice_dev && (voice_dev == membership || voice_dev == data)))
        die('Voice and IPTV VLANs must use distinct interfaces from the Internet WAN\n');
    if (voice_dev && int(voice.vid) == reserved.iptv) {
        // The WAN uses an inner VLAN. Its existing 802.1Q parent can also
        // receive unstacked voice traffic. A duplicate VLAN netdev cannot.
        let outer = resolve(config.get('network', 'wan', 'device')).tags[0].name;
        if (match(outer, /^[A-Za-z0-9_.-]{1,15}$/)?.[0] != outer || outer == '.' || outer == '..')
            die('Invalid WAN VLAN device name\n');
        voice_dev = outer;
    }
    if (voice_dev) voice_service(voice, voice_dev);
    if (membership) iptv_service(iptv, membership, data);
}
if (length(plan)) print(join('\n', plan) + '\n');
