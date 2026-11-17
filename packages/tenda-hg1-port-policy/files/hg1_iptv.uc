// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { access } from 'fs';
import { network_mode } from 'hg1_network';

function vid(value) {
    if (type(value) != 'string' || match(value, /^[0-9]{1,4}$/)?.[0] != value)
        return 0;
    let number = int(value);
    return number <= 4094 ? number : 0;
}

export function iptv_configuration(config) {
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
        let wan = config.get_all('network', 'wan');
        let tag = match(wan?.device ?? '', /^gpon0\.([0-9]{1,4})(\.[0-9]{1,4})*$/);
        if (wan?.proto != 'none' && tag) push(assigned, vid(tag[1]));

        for (let vlan in [vid(profile.membership_vid), vid(profile.data_vid || profile.membership_vid)]) {
            if (vlan && index(assigned, vlan) >= 0) {
                conflict = vlan;
                break;
            }
        }
    }

    return { installed, conflict, profile: conflict == null ? profile : {} };
}
