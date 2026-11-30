#!/usr/bin/env python3
"""Replay deterministic cumulative samples through the observer's actual filter."""
from pathlib import Path
import os
import shlex
import subprocess
import unittest

HERE = Path(__file__).resolve().parent
KB = 250_000  # 1,000 decimal kbit/s for a two-second interval.


def samples(intervals):
    now, rx, tx = 100, 500_000, 600_000
    rows = [f"{now} 7 {rx} {tx} 10000 6000 1500"]
    for i, (down, up) in enumerate(intervals, 1):
        now += 2
        rx += down
        tx += up
        rows.append(f"{now} 7 {rx} {tx} {10000 + 200*i} {6000 + 80*i} {1500 + 50*i}")
    return rows


def replace(row, column, value):
    fields = row.split()
    fields[column] = str(value)
    return " ".join(fields)


def cases():
    idle = (100, 50)
    start = [idle] * 4
    sustained = samples(start + [(KB, 50)] * 2 + [idle] * 2)
    full = "outcome=complete last_valid_uptime_s=116.00"
    def success(name, increments, direction):
        rows = samples(start + increments * 2 + [idle] * 2)
        return (name, rows, 0, [f"trigger={direction} onset_uptime_s=108.00 confirmed_uptime_s=112.00"] + rows[1:] + [full])
    def broken(name, rows, bad, status, reason):
        return (name, rows + [bad], status, rows[-6:] + [f"outcome={reason} last_valid_uptime_s={float(rows[-1].split()[0]):.2f}"])

    trials = [success("download", [(KB, 50)], "rx"), success("upload", [(100, KB)], "tx"),
              success("bidirectional", [(KB, KB)], "both")]
    idle_rows = samples([idle] * 8)
    trials.append(("idle deadline", idle_rows, 3, idle_rows[-6:] + ["outcome=timeout reason=no_sustained_traffic last_valid_uptime_s=116.00"]))
    alternating = samples([(KB, 0), (0, KB)] * 4)
    trials.append(("isolated spikes in alternating directions", alternating, 3, alternating[-6:] + ["outcome=timeout reason=no_sustained_traffic last_valid_uptime_s=116.00"]))
    sub = samples([(KB - 1, KB - 1)] * 8)
    trials.append(("under threshold", sub, 3, sub[-6:] + ["outcome=timeout reason=no_sustained_traffic last_valid_uptime_s=116.00"]))
    rows = samples(start)
    next_row = samples(start + [idle])[-1]
    for name, column, value, reason in [
        ("ifindex replacement", 1, 8, "ifindex_changed"),
        ("PPP receive counter reset", 2, 0, "counter_decreased"),
        ("PPP transmit counter reset", 3, 0, "counter_decreased"),
        ("CPU counter reset", 6, 0, "counter_decreased"),
        ("stalled clock", 0, 108, "uptime_not_increasing"),
        ("missing sample interval", 0, 116, "sample_gap"),
        ("inconsistent CPU deltas", 5, 6750, "cpu_delta_inconsistent"),
    ]:
        trials.append(broken(name, rows, replace(next_row, column, value), 5, "discontinuity reason=" + reason))
    trials.append(broken("interface changed during read", rows, "ifindex_changed", 5, "discontinuity reason=ifindex_changed"))
    trials.append(broken("interface disappeared", rows, "unavailable", 4, "unavailable reason=sample_read_failed"))
    trials.append(broken("truncated row", rows, "110 7 500000", 4, "unavailable reason=malformed_sample"))
    trials.append(broken("counter beyond AWK integer precision", rows, replace(next_row, 2, 2**53), 4, "unavailable reason=counter_precision"))
    trials.append(("short input", rows, 4, rows + ["outcome=unavailable reason=input_ended last_valid_uptime_s=108.00"]))
    # The reset after the confirmed trigger must fail rather than label the partial test complete.
    trials.append(("post-trigger discontinuity", sustained[:-1] + [replace(sustained[-1], 1, 8)], 5,
                   ["trigger=rx onset_uptime_s=108.00 confirmed_uptime_s=112.00"] + sustained[1:-1] +
                   ["outcome=discontinuity reason=ifindex_changed last_valid_uptime_s=114.00"]))
    immediate = samples([(KB, 0)] * 2 + [idle] * 2)
    trials.append(("immediate traffic", immediate, 0,
                   ["trigger=rx onset_uptime_s=100.00 confirmed_uptime_s=104.00"] + immediate +
                   ["outcome=complete last_valid_uptime_s=108.00"]))
    armed = "armed uptime_s=100.00 ifindex=7"
    return [(name, rows, status, [armed] + expected) for name, rows, status, expected in trials] + [
        ("unavailable before the first sample", ["unavailable"], 4,
         ["outcome=unavailable reason=sample_read_failed"])]


class ArmedCapture(unittest.TestCase):
    def test_samples_and_exit_status(self):
        awk = shlex.split(os.environ.get("AWK", "awk"))
        args = ["-v", "wait_s=16", "-v", "post_s=4", "-v", "interval_s=2", "-v", "kbps=1000",
                "-f", str(HERE / "router-rate-trigger.awk")]
        for name, rows, status, expected in cases():
            with self.subTest(name=name):
                done = subprocess.run(awk + args, input="\n".join(rows) + "\n", capture_output=True, text=True)
                self.assertEqual(done.returncode, status, done.stderr)
                self.assertEqual(done.stdout.splitlines(), expected)
                self.assertEqual(done.stderr, "")


if __name__ == "__main__":
    unittest.main()
