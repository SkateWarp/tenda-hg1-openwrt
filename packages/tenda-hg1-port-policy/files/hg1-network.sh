# SPDX-License-Identifier: GPL-2.0-only

hg1_network_mode() {
	local mode
	mode=$(uci -q get hg1.main.mode) || return 1
	if [ "$mode" = router ] && [ "$(uci -q get network.wan.proto)" = pppoe_half ]; then
		mode=half_bridge
	fi
	printf '%s\n' "$mode"
}
