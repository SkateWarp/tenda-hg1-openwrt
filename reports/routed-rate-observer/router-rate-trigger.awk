# SPDX-License-Identifier: GPL-2.0-only
# Consume absolute interface/CPU samples from router-rate-observe.sh.
# Six timestamps retain three baseline intervals plus the two trigger intervals.
BEGIN { capacity = 6 }

function emit_recent(    start, i) {
	start = count > capacity ? count - capacity : 0
	for (i = start; i < count; i++)
		print ring[i % capacity]
}

function stop(code, reason) {
	if (!triggered)
		emit_recent()
	printf "outcome=%s", code == 0 ? "complete" : (code == 3 ? "timeout" : (code == 4 ? "unavailable" : "discontinuity"))
	if (reason != "")
		printf " reason=%s", reason
	if (count)
		printf " last_valid_uptime_s=%.2f", last_time
	printf "\n"
	fflush()
	finished = 1
	exit code
}

$0 == "ifindex_changed" { stop(5, "ifindex_changed") }
$0 == "unavailable" { stop(4, "sample_read_failed") }

{
	if (NF != 7 || $1 !~ /^[0-9]+([.][0-9]+)?$/)
		stop(4, "malformed_sample")
	for (i = 2; i <= 7; i++) {
		if ($i !~ /^[0-9]+$/)
			stop(4, "malformed_sample")
		if ($i + 0 > 9007199254740991)
			stop(4, "counter_precision")
	}
	now = $1 + 0
	if ($2 == 0)
		stop(4, "invalid_ifindex")
	if (count) {
		if ($2 != previous[2])
			stop(5, "ifindex_changed")
		elapsed = now - last_time
		if (elapsed <= 0)
			stop(5, "uptime_not_increasing")
		if (elapsed > 3 * interval_s)
			stop(5, "sample_gap")
		for (i = 3; i <= 7; i++)
			if ($i + 0 < previous[i])
				stop(5, "counter_decreased")
		if (($6 - previous[6]) + ($7 - previous[7]) > $5 - previous[5])
			stop(5, "cpu_delta_inconsistent")
		rx_hot = ($3 - previous[3]) * 8 >= kbps * 1000 * elapsed
		tx_hot = ($4 - previous[4]) * 8 >= kbps * 1000 * elapsed
		rx_run = rx_hot ? rx_run + 1 : 0
		tx_run = tx_hot ? tx_run + 1 : 0
	} else {
		started = now
		printf "armed uptime_s=%.2f ifindex=%s\n", now, $2
		fflush()
	}
	ring[count % capacity] = $0
	times[count % capacity] = now
	count++
	for (i = 2; i <= 7; i++)
		previous[i] = $i + 0
	last_time = now
	if (triggered) {
		print $0
		fflush()
		if (now - confirmed >= post_s)
			stop(0, "")
	} else if (now - started <= wait_s && (rx_run >= 2 || tx_run >= 2)) {
		triggered = 1
		confirmed = now
		direction = rx_run >= 2 && tx_run >= 2 ? "both" : (rx_run >= 2 ? "rx" : "tx")
		printf "trigger=%s onset_uptime_s=%.2f confirmed_uptime_s=%.2f\n", direction, times[(count - 3) % capacity], confirmed
		emit_recent()
		fflush()
	} else if (now - started >= wait_s) {
		stop(3, "no_sustained_traffic")
	}
}

END {
	if (!finished)
		stop(4, "input_ended")
}
