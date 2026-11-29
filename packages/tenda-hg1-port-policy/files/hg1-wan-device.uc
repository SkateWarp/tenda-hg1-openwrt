#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { cursor } from 'uci';
import { vlan_device_resolver } from 'hg1_network';

const config = cursor();
const device = config.get('network', 'wan', 'device') || 'gpon0';
const path = vlan_device_resolver(config)(device);
const optical = path?.root == 'gpon0';

function ifname(name) {
    if (type(name) != 'string' || name == '.' || name == '..' ||
        match(name, /^[a-zA-Z0-9_.-]{1,15}$/)?.[0] != name)
        die('Invalid WAN device name\n');
    return name;
}

if (!path && index(device, 'gpon0.') == 0)
    die('Invalid GPON WAN VLAN device\n');

const access = device == 'gpon0' || (optical && path.depth == 1 && path.outer_type == '8021q' && path.outer_vid > 0);

switch (ARGV[0]) {
case 'access':
    print(access ? '1\n' : '0\n');
    break;
case 'vid':
    print((optical ? path.outer_vid : 0) + '\n');
    break;
case 'l34':
    // The kernel checks the live netdevices, VLAN QoS and GEM ownership.
    // Avoid requesting hardware for tag stacks its NETIF cannot produce.
    let proto = config.get('network', 'wan', 'proto');
    let eligible = access && index(['pppoe', 'dhcp', 'static'], proto) >= 0;
    print(eligible ? '1\n' : '0\n');
    break;
case 'retire':
    // Check and remove leaf devices before their parents. These names come
    // from UCI. The caller must verify parent ifindex, TPID and VID in Linux.
    if (optical) {
        let rows = [];
        for (let i = length(path.tags) - 1; i >= 0; i--) {
            let t = path.tags[i];
            let child = i + 1 < length(path.tags) ? ifname(path.tags[i+1].name) : '-';
            let parent = i ? ifname(path.tags[i-1].name) : 'gpon0';
            let proto = t.type == '8021ad' ? '802.1ad' : '802.1Q';
            push(rows, join(' ', [ifname(t.name), parent, proto, t.vid, child]));
        }
        print(join('\n', rows) + '\n');
    }
    break;
case 'pppoe-mtu':
    // An explicit netifd device is already independent of the PPP MTU.
    // A second section with the same name can replace its VLAN type.
    let configured = {};
    config.foreach('network', 'device', d => {
        if (d['.name'] != 'hg1_pppoe_link' && d['.name'] != 'hg1_pppoe_parent' && d.name)
            configured[d.name] = true;
    });
    function set_mtu(section, name) {
        if (configured[name]) return;
        print('set network.' + section + '=device\nset network.' + section +
              '.name=' + name + '\nset network.' + section + '.mtu=1500\n');
    }
    if (index(device, '@') != 0)
        set_mtu('hg1_pppoe_link', ifname(device));
    else if (path)
        set_mtu('hg1_pppoe_link', ifname(path.tags[length(path.tags)-1].name));
    if (optical)
        set_mtu('hg1_pppoe_parent', 'gpon0');
    break;
default:
    die('Use access, vid, l34, retire or pppoe-mtu\n');
}
