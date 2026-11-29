#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Observe the currently selected IPv4 route and its single-tag optical bearer.
set -eu

fail() { echo "$*" >&2; exit 1; }
vid_only=false
if [ "${1:-}" = --vid-only ]; then vid_only=true; shift; fi
[ "$#" = 4 ] || fail "usage: $0 [--vid-only] NETWORK LAN_INGRESS SOURCE_IPV4 DESTINATION_IPV4"
network=$1 ingress=$2 src=$3 dst=$4
for name in "$network" "$ingress"; do
	case "$name" in ''|*[!a-zA-Z0-9_.-]*|-*) fail "invalid interface name" ;; esac
done
for addr in "$src" "$dst"; do
	case "$addr" in ''|*[!0-9.]*) fail "expected an IPv4 address" ;; esac
done

# netifd declares the protocol, lower and L3 device. The forwarded route
# must actually leave through that same L3 device for this input tuple.
route_identity() {
	status=$(ubus call "network.interface.$network" status)
	get() { printf '%s\n' "$status" | jsonfilter -e "@.$1"; }
	[ "$(get up)" = true ] || fail "interface is down"
	proto=$(get proto)
	case "$proto" in pppoe|static|dhcp) ;; *) fail "unsupported routed protocol" ;; esac
	upper=$(get device)
	l3=$(get l3_device)
	for name in "$upper" "$l3"; do
		case "$name" in ''|*[!a-zA-Z0-9_.-]*|-*) fail "missing routed device" ;; esac
	done
	[ "$proto" = pppoe ] || [ "$l3" = "$upper" ] || fail "unsupported L3 device stack"
	[ "$proto" != pppoe ] || [ "$l3" != "$upper" ] || fail "missing PPP device"

	route=$(ip -4 route get "$dst" from "$src" iif "$ingress")
	out=$(printf '%s\n' "$route" | awk 'NR==1 {for(i=1;i<NF;i++)if($i=="dev"){print $(i+1);exit}}')
	[ "$out" = "$l3" ] || fail "forwarded route uses another interface"
	[ ! -e "/sys/class/net/$upper/master" ] || fail "VLAN device is enslaved"
	[ -e "/sys/class/net/$upper/lower_gpon0" ] || fail "expected one VLAN directly above gpon0"
	details=$(ip -d -o link show dev "$upper")
	vid=$(printf '%s\n' "$details" | awk '{for(i=1;i+4<=NF;i++)if($i=="vlan" && $(i+1)=="protocol" && $(i+2)=="802.1Q" && $(i+3)=="id")print $(i+4)}')
	case "$vid" in ''|*[!0-9]*) fail "single 802.1Q VID unavailable" ;; esac
	upper_index=$(cat "/sys/class/net/$upper/ifindex") || fail "VLAN device disappeared"
	l3_index=$(cat "/sys/class/net/$l3/ifindex") || fail "L3 device disappeared"
	printf '%s %s %s %s %s %s\n' "$vid" "$proto" "$upper" "$upper_index" "$l3" "$l3_index"
}

before=$(route_identity)
vid=${before%% *}

if "$vid_only"; then printf '%s\n' "$vid"; exit 0; fi

exec 3<>/proc/gpon_upstream_owner
printf '%s\n' "$vid" >&3
IFS= read -r reply <&3 || fail "no owner reply"
after=$(route_identity)
[ "$after" = "$before" ] || fail "route or bearer changed during the query"
printf '%s\n' "$reply"
case "$reply" in *' unavailable') exit 1 ;; esac
