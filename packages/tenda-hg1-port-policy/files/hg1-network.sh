# SPDX-License-Identifier: GPL-2.0-only

hg1_network_mode() {
	local mode
	mode=$(uci -q get hg1.main.mode) || return 1
	if [ "$mode" = router ] && [ "$(uci -q get network.wan.proto)" = pppoe_half ]; then
		mode=half_bridge
	fi
	printf '%s\n' "$mode"
}

# This opt-in belongs to the WAN protocol, separately from routed acceleration.
hg1_half_download_requested() {
	local value
	[ "$(uci -q get network.wan.proto)" = pppoe_half ] || return 1
	value=$(uci -q get network.wan.half_bridge_download_offload) || value=0
	case "$value" in
		1|on|true|yes) return 0 ;;
		0|off|false|no|'') return 1 ;;
		*) return 2 ;;
	esac
}
