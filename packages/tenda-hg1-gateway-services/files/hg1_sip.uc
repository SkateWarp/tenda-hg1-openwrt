// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { access } from 'fs';

export function ipv4(value, prefix, label) {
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

function port(value, minimum, label) {
    if (type(value) != 'string' || match(value, /^[0-9]{1,5}$/)?.[0] != value ||
        int(value) < minimum || int(value) > 65535)
        die('Invalid ' + label + '\n');
    return int(value);
}

export function voice_sip(voice) {
    let mode = voice.sip_mode ?? 'route';
    if (mode == 'route')
        return null;
    if (mode != 'proxy')
        die('Invalid SIP mode\n');
    if (access('/usr/libexec/hg1-siproxd.xz', 'r') !== true)
        return null;

    let server = ipv4(voice.sip_server, false, 'SIP registrar');
    let client = ipv4(voice.sip_client, false, 'LAN SIP client');
    let media = ipv4(voice.sip_media || server + '/32', true, 'SIP media network');
    let listen = port(voice.sip_listen_port ?? '5060', 1024, 'local SIP port');
    let registrar = port(voice.sip_server_port ?? '5060', 1, 'registrar SIP port');
    let rtp_min = port(voice.sip_rtp_min ?? '16384', 1024, 'first RTP port');
    let rtp_max = port(voice.sip_rtp_max ?? '16447', 1024, 'last RTP port');
    if (rtp_min % 2 || !(rtp_max % 2) || rtp_max < rtp_min ||
        rtp_max - rtp_min > 127 || (listen >= rtp_min && listen <= rtp_max))
        die('RTP ports must form up to 64 even/odd pairs outside the SIP listen port\n');
    return { client, server, media, listen, registrar, rtp_min, rtp_max };
}
