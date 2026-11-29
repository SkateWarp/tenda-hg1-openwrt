// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { access } from 'fs';
import { network_mode, vlan_device_resolver, interface_vlan_owners, service_vlan_owners } from 'hg1_network';

function vid(value) {
    if (type(value) != 'string' || match(value, /^[0-9]{1,4}$/)?.[0] != value)
        return 0;
    let number = int(value);
    return number <= 4094 ? number : 0;
}

export function iptv_configuration(config, resolve) {
    let installed = access('/usr/libexec/hg1-omcproxy', 'x') === true;
    let profile = installed ? config.get_all('hg1_services', 'iptv') ?? {} : {};
    let conflict = null;

    // Services assigned while the IPTV runtime was absent keep their VLANs
    // when it is reinstalled. Keep the saved IPTV fields for editing in LuCI.
    if (profile.enabled == '1' && network_mode(config) == 'router' &&
        !config.get('network', 'hg1_iptv')) {
        let bridged = config.get('hg1', 'main', 'bridge_vlan');
        let assigned = type(bridged) == 'array' ? map(bridged, vid) : [];
        let voice = config.get_all('hg1_services', 'voice');
        if (voice?.enabled == '1') push(assigned, vid(voice.vid));
        let existing = service_vlan_owners(config, resolve).iptv;

        for (let vlan in [vid(profile.membership_vid), vid(profile.data_vid || profile.membership_vid)]) {
            if (vlan && (existing[vlan] != null || index(assigned, vlan) >= 0)) {
                conflict = vlan;
                break;
            }
        }
    }

    return { installed, conflict, profile: conflict == null ? profile : {} };
}

// Direct bridging redirects either TPID and all inner tags with the given
// outer VID. Check both ports before installing a redirect.
export function routed_vlan_owners(config) {
    let resolve = vlan_device_resolver(config);
    let routed = interface_vlan_owners(config, resolve);

    function assign(value, owner) {
        let tag = vid(value);
        if (!tag) die('Invalid VLAN for ' + owner + '\n');
        routed[tag] = owner;
    }
    let voice = config.get_all('hg1_services', 'voice');
    if (voice?.enabled == '1') assign(voice.vid, 'Voice');
    let iptv = iptv_configuration(config, resolve).profile;
    if (iptv.enabled == '1') {
        assign(iptv.membership_vid, 'IPTV membership');
        assign(iptv.data_vid || iptv.membership_vid, 'IPTV data');
    }
    return routed;
}
