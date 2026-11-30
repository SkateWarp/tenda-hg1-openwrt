#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Read aggregate counters from the HG1 while separate endpoints measure traffic.
set -eu

usage() {
	echo "Usage: sh $0 [interface [intervals [seconds_per_interval]]]" >&2
	echo "       sh $0 --arm [interface] [--wait seconds] [--post seconds] [--interval seconds] [--threshold-kbps rate]" >&2
	exit 2
}

positive() {
	case "$1" in ''|0*|*[!0-9]*|?????????*) return 1 ;; esac
	[ "$1" -le "$2" ]
}

armed=0
if [ "${1:-}" = --arm ]; then
	armed=1
	shift
	iface=pppoe-wan
	case "${1:-}" in ''|--*) ;; *) iface=$1; shift ;; esac
	delay=2
	wait_seconds=600
	post_seconds=60
	threshold=1000
	while [ "$#" -gt 0 ]; do
		[ "$#" -ge 2 ] || usage
		case "$1" in
			--wait) positive "$2" 3600 || usage; wait_seconds=$2 ;;
			--post) positive "$2" 3600 || usage; post_seconds=$2 ;;
			--interval) positive "$2" 60 || usage; delay=$2 ;;
			--threshold-kbps) positive "$2" 10000000 || usage; threshold=$2 ;;
			*) usage ;;
		esac
		shift 2
	done
	[ "$wait_seconds" -ge "$((2 * delay))" ] || usage
	filter=$(dirname "$0")/router-rate-trigger.awk
	[ -r "$filter" ] || { echo "Missing trigger filter: $filter" >&2; exit 2; }
else
	[ "$#" -le 3 ] || usage
	iface=${1:-eth0}
	count=${2:-10}
	delay=${3:-2}
	positive "$count" 3600 && positive "$delay" 60 || usage
fi

case "$iface" in ''|.|..|*[!a-zA-Z0-9_.-]*) usage ;; esac
[ "${#iface}" -le 15 ] || usage
net=/sys/class/net/$iface
if [ ! -r "$net/statistics/rx_bytes" ] || [ ! -r "$net/statistics/tx_bytes" ]; then
	if [ "$armed" = 1 ]; then
		echo "outcome=unavailable reason=interface_counters"
		exit 4
	fi
	echo "Interface counters unavailable" >&2
	exit 1
fi

boundary() {
	phase=$1
	if [ -r /proc/net/nf_conntrack ] && counts=$(awk -v p="$phase" '
			{
				hw = ($0 ~ /(^|[[:space:]])\[HW_OFFLOAD\]([[:space:]]|$)/)
				sw = ($0 ~ /(^|[[:space:]])\[OFFLOAD\]([[:space:]]|$)/)
				if (hw) hard++
				else if (sw) soft++
				all++
			}
			END { printf "conntrack %s total=%.0f sw_only=%.0f hw=%.0f\n", p, all+0, soft+0, hard+0 }
		' /proc/net/nf_conntrack 2>/dev/null); then
		printf '%s\n' "$counts"
	else
		echo "conntrack $phase unavailable"
	fi
	if [ -r /proc/flowdump ] && counts=$(awk -v p="$phase" '
			$1 ~ /^(engine_enabled|gpon_inhibited|provisioned|wan_retiring|hits_now|hits_seen)$/ &&
			NF == 2 && $2 ~ /^[0-9]+$/ { printf "asic %s %s=%s\n", p, $1, $2 }
		' /proc/flowdump 2>/dev/null) && [ -n "$counts" ]; then
		printf '%s\n' "$counts"
	else
		echo "asic $phase unavailable"
	fi
}

sample() {
	awk -v net="$net" -v armed="$armed" '
		function readone(path,    line, status) {
			status = (getline line < path)
			close(path)
			if (status != 1) exit 1
			return line
		}
		BEGIN {
			split(readone("/proc/uptime"), uptime, " ")
			split(readone("/proc/stat"), cpu, " ")
			if (cpu[1] != "cpu") exit 1
			if (armed) idx_before = readone(net "/ifindex")
			rx = readone(net "/statistics/rx_bytes")
			tx = readone(net "/statistics/tx_bytes")
			idx = readone(net "/ifindex")
			if (armed && idx_before != idx) { print "ifindex_changed"; exit }
			if (rx !~ /^[0-9]+$/ || tx !~ /^[0-9]+$/ || idx !~ /^[0-9]+$/) exit 1
			total = 0
			for (i = 2; i <= 9; i++) total += cpu[i]
			printf "%s %s %s %s %.0f %.0f %.0f\n", uptime[1], idx, rx, tx, total, cpu[5]+cpu[6], cpu[8]
		}'
}

if [ "$armed" = 1 ]; then
	header='uptime_s ifindex rx_bytes tx_bytes cpu_total_ticks cpu_idle_iowait_ticks cpu_softirq_ticks'
	printf 'watch interface=%s wait_s=%s post_s=%s interval_s=%s threshold_kbps=%s\n' "$iface" "$wait_seconds" "$post_seconds" "$delay" "$threshold"
	boundary arm
	echo "$header"
	# The producer uses the same raw reader as positional mode. Closing the
	# filter stops it on its next write. No traffic data is buffered on disk.
	if (
		limit=$(((wait_seconds + post_seconds) / delay + 4))
		i=0
		while [ "$i" -lt "$limit" ]; do
			sample || { echo "unavailable"; exit 1; }
			i=$((i + 1))
			sleep "$delay" || exit 1
		done
	) | awk -v wait_s="$wait_seconds" -v post_s="$post_seconds" -v interval_s="$delay" \
		-v kbps="$threshold" -f "$filter"; then
		result=0
	else
		result=$?
	fi
	boundary finish
	exit "$result"
fi

boundary begin
echo "interface=$iface"
echo "uptime_s ifindex rx_bytes tx_bytes cpu_total_ticks cpu_idle_iowait_ticks cpu_softirq_ticks"
sample
i=0
while [ "$i" -lt "$count" ]; do
	sleep "$delay"
	sample
	i=$((i+1))
done
boundary end
