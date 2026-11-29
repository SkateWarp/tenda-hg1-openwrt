// SPDX-License-Identifier: GPL-2.0-only
'use strict';

export function network_mode(config) {
    let mode = config.get('hg1', 'main', 'mode');
    return mode == 'router' && config.get('network', 'wan', 'proto') == 'pppoe_half' ? 'half_bridge' : mode;
}

/* Resolve explicit netifd VLAN devices before interpreting dotted names.
 * Work back toward the wire, so a named inner device still owns its outer VID. */
export function vlan_device_resolver(config) {
    let named = {};
    config.foreach('network', 'device', d => {
        if (d.name && d.type)
            named[d.name] = d;
    });
    return function(device) {
        let tags = [], seen = {};
        while (type(device) == 'string' && length(device)) {
            if (index(['gpon0', 'eth0', 'br-lan'], device) >= 0) {
                if (!length(tags)) return null;
                // netifd names an implicit child with its decimal VID on
                // the actual parent, including at each level of a stack.
                let parent = device;
                for (let tag in tags) {
                    tag.name ??= parent + '.' + tag.vid;
                    parent = tag.name;
                }
                return { root: device, tags, depth: length(tags),
                         outer_vid: tags[0].vid, outer_type: tags[0].type };
            }
            if (seen[device]) return null;
            seen[device] = true;

            let parent, id, protocol;
            let d = named[device];
            if (d) {
                if (index(['8021q', '8021ad'], d.type) < 0) return null;
                parent = d.ifname;
                id = d.vid;
                protocol = d.type;
            } else {
                let parts = match(device, /^(.+)\.([0-9]{1,4})$/);
                if (parts?.[0] != device) return null;
                parent = parts[1];
                id = parts[2];
                protocol = '8021q';
            }
            if (type(id) != 'string' || match(id, /^[0-9]{1,4}$/)?.[0] != id || int(id) > 4094)
                return null;
            unshift(tags, { name: d ? device : null, vid: int(id), type: protocol });
            device = parent;
        }
        return null;
    };
}

// The managed voice interface uses unstacked IP on a GPON 802.1Q device.
// IPTV takes control of its parent device, including tc filters on a split
// multicast data VLAN. Its reservation also covers a WAN nested below it.
export function wan_service_vlans(config, resolve) {
    let wan = config.get_all('network', 'wan');
    let path;
    if (wan?.device && wan.proto != 'none') {
        resolve ??= vlan_device_resolver(config);
        path = resolve(wan.device);
    }
    let vid = path?.root == 'gpon0' && path.outer_type == '8021q' ? path.outer_vid : null;
    return { voice: path?.depth == 1 ? vid : null, iptv: vid };
}

// A routed interface owns the device even when its link is temporarily down.
// IPTV takes the outer device, whereas untagged voice IP can share a parent
// with services that terminate on an inner tag.
export function service_vlan_owners(config, resolve) {
    resolve ??= vlan_device_resolver(config);
    let owners = { direct: {}, voice: {}, iptv: {}, parents: {} }, bridges = {};
    config.foreach('network', 'device', d => {
        if (d.type == 'bridge' && d.name && d.ports)
            bridges[d.name] = type(d.ports) == 'array' ? d.ports : [d.ports];
    });

    function reserve(name, iface) {
        if (!iface?.device || (iface.proto == 'none' && !bridges[iface.device]))
            return;
        let pending = [iface.device], seen = {};
        while (length(pending)) {
            let device = pop(pending);
            if (type(device) != 'string' || seen[device]) continue;
            seen[device] = true;
            if (bridges[device]) {
                for (let port in bridges[device]) push(pending, port);
                continue;
            }
            let path = resolve(device);
            if (!path?.outer_vid) continue;
            let tag = path.outer_vid;
            // Direct TC rules match the outer VID on both ports and TPIDs.
            owners.direct[tag] = name;
            if (path.root != 'gpon0' || path.outer_type != '8021q') continue;
            owners.iptv[tag] = name;
            owners.parents[tag] = path.tags[0].name;
            if (path.depth == 1) owners.voice[tag] = name;
        }
    }

    reserve('wan', config.get_all('network', 'wan'));
    config.foreach('network', 'interface', i => {
        let name = i['.name'];
        if (i.disabled != '1' && index(['wan', 'hg1_voice', 'hg1_iptv',
                                        'hg1_iptv_data', 'hg1_direct'], name) < 0)
            reserve(name, i);
    });
    return owners;
}

export function interface_vlan_owners(config, resolve) {
    return service_vlan_owners(config, resolve).direct;
}
