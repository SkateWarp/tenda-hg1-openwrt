#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Read aggregate counters from the HG1 while separate endpoints measure traffic.
set -eu

usage() {
	echo "Usage: sh $0 [interface [intervals [seconds_per_interval]]]" >&2
	exit 2
}

[ "$#" -le 3 ] || usage
iface=${1:-eth0}
count=${2:-10}
delay=${3:-2}
case "$iface" in ''|.|..|*[!a-zA-Z0-9_.-]*) usage ;; esac
[ "${#iface}" -le 15 ] || usage
case "$count" in ''|*[!0-9]*|0*) usage ;; esac
case "$delay" in ''|*[!0-9]*|0*) usage ;; esac
[ "$count" -le 3600 ] && [ "$delay" -le 60 ] || usage
net=/sys/class/net/$iface
[ -r "$net/statistics/rx_bytes" ] && [ -r "$net/statistics/tx_bytes" ] ||
	{ echo "Interface counters unavailable" >&2; exit 1; }

boundary() {
	phase=$1
	if [ -r /proc/net/nf_conntrack ]; then
		awk -v p="$phase" '
			{
				hw = ($0 ~ /(^|[[:space:]])\[HW_OFFLOAD\]([[:space:]]|$)/)
				sw = ($0 ~ /(^|[[:space:]])\[OFFLOAD\]([[:space:]]|$)/)
				if (hw) hard++
				else if (sw) soft++
				all++
			}
			END { printf "conntrack %s total=%.0f sw_only=%.0f hw=%.0f\n", p, all+0, soft+0, hard+0 }
		' /proc/net/nf_conntrack
	else
		echo "conntrack $phase unavailable"
	fi
	if [ -r /proc/flowdump ]; then
		awk -v p="$phase" '
			$1 ~ /^(engine_enabled|gpon_inhibited|provisioned|wan_retiring|hits_now|hits_seen)$/ &&
			NF == 2 && $2 ~ /^[0-9]+$/ { printf "asic %s %s=%s\n", p, $1, $2 }
		' /proc/flowdump
	else
		echo "asic $phase unavailable"
	fi
}

sample() {
	awk -v net="$net" '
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
			rx = readone(net "/statistics/rx_bytes")
			tx = readone(net "/statistics/tx_bytes")
			idx = readone(net "/ifindex")
			if (rx !~ /^[0-9]+$/ || tx !~ /^[0-9]+$/ || idx !~ /^[0-9]+$/) exit 1
			total = 0
			for (i = 2; i <= 9; i++) total += cpu[i]
			printf "%s %s %s %s %.0f %.0f %.0f\n", uptime[1], idx, rx, tx, total, cpu[5]+cpu[6], cpu[8]
		}'
}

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
