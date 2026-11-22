#!/usr/bin/env python3
"""Replay the synthetic 100-packet case in the ME 280 qualification report."""

import argparse
from collections import Counter
from fractions import Fraction
import json
from pathlib import Path


PACKET_BYTES = 1500
CIR_BYTES_PER_MS = 125
PIR_BYTES_PER_MS = 375
CBS_BYTES = 3000
PBS_BYTES = 9000
CUTOFF_MS = 540


def classify_rfc2698(arrivals):
    """Colour-blind RFC 2698 with both buckets initially full."""
    committed = CBS_BYTES
    peak = PBS_BYTES
    previous = 0
    colours = []
    for arrival in arrivals:
        elapsed = arrival - previous
        previous = arrival
        committed = min(CBS_BYTES, committed + elapsed * CIR_BYTES_PER_MS)
        peak = min(PBS_BYTES, peak + elapsed * PIR_BYTES_PER_MS)
        if peak < PACKET_BYTES:
            colours.append("red")
        elif committed < PACKET_BYTES:
            peak -= PACKET_BYTES
            colours.append("yellow")
        else:
            peak -= PACKET_BYTES
            committed -= PACKET_BYTES
            colours.append("green")
    return colours


def shape_fifo(arrivals, rate, burst):
    """Serve a FIFO through one token bucket with unbounded buffering."""
    previous = Fraction(0)
    credit = Fraction(burst)
    departures = []
    for arrival in arrivals:
        earliest = max(arrival, previous)
        credit = min(burst, credit + rate * (earliest - previous))
        wait = max(0, Fraction(PACKET_BYTES - credit, rate))
        previous = earliest + wait
        credit += rate * wait - PACKET_BYTES
        departures.append(previous)
    return departures


def pace_grants(arrivals, period, phase=0):
    """One packet per synthetic slot. Arrivals precede simultaneous grants."""
    previous = phase - period
    departures = []
    for arrival in arrivals:
        periods = -(-(arrival - phase) // period)
        eligible = phase + periods * period
        previous = max(previous + period, eligible)
        departures.append(previous)
    return departures


def departure_summary(arrivals, departures):
    if any(Fraction(time).denominator != 1 for time in departures):
        raise ValueError("The receipt expects all times in integral milliseconds")
    times = [int(time) for time in departures]
    served = sum(time <= CUTOFF_MS for time in times)
    return {
        "first_ten_departure_ms": times[:10],
        "departed_through_540_ms": served,
        "remainder_at_540_ms": len(times) - served,
        "last_departure_ms": times[-1],
        "max_queue_delay_ms": max(d - a for a, d in zip(arrivals, times)),
    }


def simulate():
    arrivals = [0] * 10 + list(range(6, CUTOFF_MS + 1, 6))
    colours = classify_rfc2698(arrivals)
    return {
        "rfc2698_colour_blind_initial_ten": dict(Counter(colours[:10])),
        "rfc2698_colour_blind_all": dict(Counter(colours)),
        "fifo_peak_shaper": departure_summary(
            arrivals, shape_fifo(arrivals, PIR_BYTES_PER_MS, PBS_BYTES)
        ),
        "fifo_committed_rate_control_comparator": departure_summary(
            arrivals, shape_fifo(arrivals, CIR_BYTES_PER_MS, CBS_BYTES)
        ),
        "synthetic_slots_1500_bytes_per_10_ms": departure_summary(
            arrivals, pace_grants(arrivals, period=10)
        ),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check-receipt", type=Path, metavar="JSON",
        help="Compare with the saved oracle_results field before printing",
    )
    args = parser.parse_args()
    results = simulate()
    if args.check_receipt:
        expected = json.loads(args.check_receipt.read_text())["oracle_results"]
        if expected != results:
            parser.exit(1, "Synthetic output differs from the receipt\n")
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
