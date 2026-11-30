#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only

[ -x /usr/sbin/pppd ] || exit 0

. /lib/functions.sh
. /lib/functions/network.sh
. ../netifd-proto.sh
INCLUDE_ONLY=1 . /lib/netifd/proto/ppp.sh
init_proto "$@"

proto_pppoe_half_init_config() {
	proto_pppoe_init_config
	proto_config_add_string half_bridge_mac
	proto_config_add_boolean half_bridge_download_offload
}

proto_pppoe_half_setup() {
	local mac
	if [ "$1" != wan ]; then
		proto_notify_error "$1" INVALID_INTERFACE
		proto_block_restart "$1"
		return 1
	fi
	mac=$(/usr/sbin/hg1-half-bridge validate) || return 1
	if [ "$(uci -q get hg1.main.mode)" = passthrough ] ||
	   [ "$(uci -q get dhcp.lan.ignore)" != 1 ] ||
	   [ "$(uci -q get firewall.hg1_half_bridge)" != include ] ||
	   [ "$(uci -q get hg1.main.applied_half_bridge_mac)" != "$mac" ]; then
		proto_notify_error "$1" HALF_BRIDGE_POLICY_PENDING
		return 1
	fi
	json_add_string pppname pppoe-wan
	json_add_string ipv6 0
	proto_pppoe_setup "$@"
}

proto_pppoe_half_teardown() {
	# Close the optional PPP ingress fast path before winding down the owned link.
	if [ -e /var/run/hg1-half-bridge/download-owned ]; then
		/usr/sbin/hg1-half-bridge stop || return 1
	fi
	proto_pppoe_teardown "$@"
}

[ -f /usr/lib/pppd/*/pppoe.so ] && add_protocol pppoe_half
