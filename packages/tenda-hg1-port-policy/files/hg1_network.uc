// SPDX-License-Identifier: GPL-2.0-only
'use strict';

export function network_mode(config) {
    let mode = config.get('hg1', 'main', 'mode');
    return mode == 'router' && config.get('network', 'wan', 'proto') == 'pppoe_half' ? 'half_bridge' : mode;
}
