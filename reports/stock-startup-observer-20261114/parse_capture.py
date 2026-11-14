#!/usr/bin/env python3
"""Validate the compact observer report from a private original-kernel log."""
import argparse
import collections
from pathlib import Path
import re
import sys


SUMMARY = re.compile(
    r"^(?:<6>)?HG1START count=([0-9,]+) saved=(\d+) dropped=(\d+) "
    r"pending=(\d+) conflicts=([a-f0-9]+) root_changed=(\d+) "
    r"deadline=([01]) ticks=([a-f0-9]+),([a-f0-9]+)$", re.M
)
CALL = re.compile(
    r"^(?:<6>)?HG1START_CALL n=(\d+) op=(\d+) arg=(\d+),(\d+) "
    r"caller=([a-f0-9]+) order=(\d+),(\d+) tick=([a-f0-9]+),([a-f0-9]+) "
    r"ret=(-?\d+)$", re.M
)
PAD = re.compile(r"^(?:<6>)?HG1START_PAD n=(\d+) data=([a-f0-9]+),([a-f0-9]+) "
                 r"dir=([a-f0-9]+),([a-f0-9]+) sel0=([a-f0-9]+),([a-f0-9]+) "
                 r"sel1=([a-f0-9]+),([a-f0-9]+) mode=([a-f0-9]+),([a-f0-9]+)$", re.M)
OPERATIONS = ("autoDisTx DAL", "PON mode DAL", "GPIO DATA", "GPIO direction",
              "GPIO selection", "autoDisTx set option")
PAD_FIELDS = ("data", "direction", "select0", "select1", "io_mode")


def tick_delta(new, old):
    return (int(new, 16) - int(old, 16)) & 0xffffffff


def parse(raw):
    text = raw.decode("ascii", errors="replace").replace("\r", "")
    summaries = list(SUMMARY.finditer(text))
    if len(summaries) != 1:
        raise ValueError("Expected exactly one capture summary")
    counts, saved, dropped, pending, conflicts, changed, deadline, start, end = summaries[0].groups()
    counts = list(map(int, counts.split(",")))
    if len(counts) != len(OPERATIONS):
        raise ValueError("Invalid operation counts")
    if any(int(v, 16) for v in (dropped, pending, conflicts, changed)):
        raise ValueError("Capture has missing records or invalid restoration")
    for marker in ("HG1START_CONTEXT entry=0 return=0", "HG1START_END",
                   "HG1START_CLOSE result=0"):
        if not re.search(r"^(?:<6>)?" + re.escape(marker) + "$", text, re.M):
            raise ValueError("Incomplete or unsuccessful capture")

    elapsed = tick_delta(end, start)
    calls, pads = CALL.findall(text), PAD.findall(text)
    if not elapsed or elapsed >= (1 << 31) or int(saved) != len(calls) or len(calls) != len(pads):
        raise ValueError("Inconsistent window or record count")
    rows, order = [], []
    for index, (call, pad) in enumerate(zip(calls, pads), 1):
        number, op, first, second, caller, entered, returned, begin, finish, result = call
        enter_tick, return_tick = tick_delta(begin, start), tick_delta(finish, start)
        op = int(op)
        if (int(number) != index or int(pad[0]) != index or op >= len(OPERATIONS)
                or int(entered) >= int(returned) or enter_tick > elapsed
                or not enter_tick <= return_tick < (1 << 31)):
            raise ValueError("Invalid captured call")
        order.extend((int(entered), int(returned)))
        row = {"operation": OPERATIONS[op], "arguments": [int(first), int(second)],
               "caller_return_address": "0x" + caller, "entry_tick_from_arm": enter_tick,
               "return_tick_from_arm": return_tick, "return": int(result)}
        row.update({key: ["0x" + a, "0x" + b]
                    for key, a, b in zip(PAD_FIELDS, pad[1::2], pad[2::2])})
        rows.append(row)
    actual = collections.Counter(row["operation"] for row in rows)
    if sorted(order) != list(range(1, 2 * len(rows) + 1)) or any(
            actual[op] != count for op, count in zip(OPERATIONS, counts)):
        raise ValueError("Order or totals do not match the report")
    return {"ticks_hz": 100, "window_ticks": elapsed, "deadline_restored": deadline == "1",
            "counts": dict(zip(OPERATIONS, counts)), "rows": rows}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("capture", type=Path)
    args = p.parse_args()
    import json
    try:
        print(json.dumps(parse(args.capture.read_bytes()), indent=2))
    except ValueError as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
