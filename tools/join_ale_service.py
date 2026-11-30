#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Join one passive parser observation to the configured downstream service candidate."""
import argparse
import json
from pathlib import Path
import re

from downstream_gem_keys import cam_bindings


def token(value, *, generation=False):
    if type(value) is not str or not re.fullmatch('[0-9a-f]{16}', value):
        raise ValueError('missing or malformed generation or module instance')
    number = int(value, 16)
    return number > 0 and (not generation or number != (1 << 64) - 1)


def number(value, maximum):
    if type(value) is not int or not 0 <= value <= maximum:
        raise ValueError('integer outside the source field range')
    return value


def input_index(line, pon_port):
    number(pon_port, 3)
    try:
        parts = [p.split('=') for p in line.split()]
        fields = {k: int(v) for k, v in parts if re.fullmatch('[0-9]+', v)}
    except (AttributeError, TypeError, ValueError) as exc:
        raise ValueError('malformed ALE sample') from exc
    if len(parts) != len(fields):
        raise ValueError('repeated or malformed ALE field')
    provenance = dict(stable=1, valid=1, source=0, command=0, mode=0,
                      input_port=pon_port, result_port=pon_port)
    if any(fields.get(k) != v for k, v in provenance.items()):
        raise ValueError('ineligible ALE sample or unconfirmed parser ingress')
    for key, maximum in dict(input_len=16383, result_len=16383, result_port_mask=255,
                             result_reason=255, result_l34_translation=1).items():
        number(fields.get(key), maximum)
    return number(fields.get('input_pon_index'), 127)


def owner(snapshot, index):
    cam_epoch, slots = cam_bindings(snapshot)
    if index not in slots or list(slots.values()).count(slots[index]) != 1:
        raise ValueError('missing or ambiguous downstream CAM owner')
    gem = slots[index]
    generation = snapshot.get('policy_generation')
    instance = snapshot.get('driver_instance')
    if not token(generation, generation=True) or not token(instance):
        raise ValueError('inactive or exhausted policy generation')
    if (snapshot.get('compiled') is not True or snapshot.get('available') is not True
            or snapshot.get('packet_engine_active') is not True
            or type(snapshot.get('error')) is not int or snapshot['error'] != 0):
        raise ValueError('published packet policy unavailable')
    routes = snapshot.get('routes')
    if type(routes) is not list or len(routes) > 64:
        raise ValueError('malformed route list')
    found = []
    for route in routes:
        if type(route) is not dict:
            raise ValueError('malformed policy route')
        route_gem = number(route.get('gem'), 4095)
        installed = number(route.get('installed'), 3)
        if not installed & 2:
            continue
        flow = number(route.get('installed_flow'), 127)
        if route_gem != gem and flow != index:
            continue
        if (route_gem != gem or flow != index or not number(route.get('direction'), 3) & 2
                or number(route.get('blocked'), 255)):
            raise ValueError('published route disagrees with its downstream CAM binding')
        found.append(tuple(number(route.get(k), 65535) for k in
                           ('uni_class', 'uni', 'ctp', 'iw_class', 'iw')))
    if len(found) != 1:
        raise ValueError('one installed downstream policy route is required')
    return (instance, generation, cam_epoch, slots, gem, found[0])


def assess(before, sample, after, pon_port):
    index = input_index(sample, pon_port)
    first = owner(before, index)
    if first != owner(after, index):
        raise ValueError('module, CAM map, generation or policy changed in the window')
    _, policy_epoch, cam_epoch, _, gem, route = first
    return dict(result='configured-downstream-candidate', input_index=index, gem=gem,
                cam_epoch=cam_epoch, policy_generation=policy_epoch,
                uni_class=route[0], uni=route[1], ctp=route[2],
                iw_class=route[3], iw=route[4])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('sample', type=Path)
    parser.add_argument('after', type=Path)
    parser.add_argument('--pon-port', required=True, type=int,
                        help='independently established parser PON ingress number')
    args = parser.parse_args()
    try:
        result = assess(json.loads(args.before.read_text()), args.sample.read_text(),
                        json.loads(args.after.read_text()), args.pon_port)
    except (OSError, TypeError, ValueError) as exc:
        parser.exit(2, f'inconclusive: {exc}\n')
    print(json.dumps(result, sort_keys=True))


if __name__ == '__main__':
    main()
