#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { cursor } from 'uci';
import { voice_sip } from 'hg1_sip';
import { network_mode } from 'hg1_network';

let config = cursor();
let voice = config.get_all('hg1_services', 'voice') ?? {};
if (network_mode(config) != 'router' || voice.enabled != '1')
    exit(0);
let sip = voice_sip(voice);
if (sip?.mode != 'proxy')
    exit(0);
let lan = ARGV[0], wan = ARGV[1];
for (let name in [lan, wan])
    if (!name || match(name, /^[A-Za-z0-9][A-Za-z0-9_.:-]{0,14}$/)?.[0] != name)
        die('Invalid SIP interface\n');
if (lan == wan)
    die('SIP requires separate LAN and voice interfaces\n');

print(join('\n', [
    'if_inbound = ' + lan,
    'if_outbound = ' + wan,
    'daemonize = 0',
    'pid_file = /var/run/hg1-sip-proxy/state/siproxd.pid',
    'registration_file = /var/run/hg1-sip-proxy/state/registrations',
    'hosts_allow_reg = ' + sip.client + '/32',
    'hosts_allow_sip = ' + sip.client + '/32,' + sip.server + '/32',
    'sip_listen_port = ' + sip.listen,
    'outbound_proxy_host = ' + sip.server,
    'outbound_proxy_port = ' + sip.registrar,
    'rtp_port_low = ' + sip.rtp_min,
    'rtp_port_high = ' + sip.rtp_max,
]) + '\n');
