#!/usr/bin/env python3
"""Resolve two explicitly assigned downstream Ethernet GEMs from /proc/gpon_services."""
import argparse
import json
from pathlib import Path
import re


def cam_bindings(document):
    if (type(document) is not dict or type(document.get("schema")) is not int
            or document["schema"] != 1):
        raise ValueError("unrecognized service snapshot")
    cam = document.get("downstream_cam")
    if type(cam) is not dict or cam.get("ready") is not True:
        raise ValueError("downstream receive bindings unavailable")
    epoch = cam.get("epoch")
    if (type(epoch) is not str or not re.fullmatch("[0-9a-f]{16}", epoch)
            or int(epoch, 16) in (0, 2**64 - 1)):
        raise ValueError("unusable binding epoch")
    entries = cam.get("bindings")
    if type(entries) is not list or len(entries) > 128:
        raise ValueError("invalid downstream binding list")

    slots = {}
    for row in entries:
        if type(row) is not dict:
            raise ValueError("invalid downstream binding")
        flow, gem = row.get("flow"), row.get("gem")
        if (type(flow) is not int or not 0 <= flow < 128 or flow in slots
                or type(gem) is not int or not 0 <= gem < 4096):
            raise ValueError("invalid or repeated downstream slot")
        slots[flow] = gem
    return epoch, slots


def resolve(document, routed, other):
    if any(type(gem) is not int or not 0 <= gem < 4096 for gem in (routed, other)):
        raise ValueError("GEM identifiers must be integers in 0..4095")
    if routed == other:
        raise ValueError("two distinct assignments are required")

    epoch, slots = cam_bindings(document)
    owners = {gem: [flow for flow, value in slots.items() if value == gem]
              for gem in (routed, other)}
    if any(len(matches) != 1 for matches in owners.values()):
        raise ValueError("each selected GEM needs exactly one confirmed downstream slot")
    return {"epoch": epoch, "routed_cam_index": owners[routed][0],
            "comparison_cam_index": owners[other][0]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("--routed-gem", required=True, type=int)
    parser.add_argument("--comparison-gem", required=True, type=int)
    args = parser.parse_args()
    try:
        with args.snapshot.open() as stream:
            keys = resolve(json.load(stream), args.routed_gem, args.comparison_gem)
    except (OSError, ValueError) as exc:
        parser.exit(1, f"Downstream GEM lookup failed: {exc}\n")
    print(json.dumps(keys, sort_keys=True))


if __name__ == "__main__":
    main()
