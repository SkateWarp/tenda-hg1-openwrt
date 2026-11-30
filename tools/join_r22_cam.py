#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Match one eligible parser index to two positive binding observations."""
import argparse
import json
from pathlib import Path

from join_ale_service import input_index, number, token


def binding(document, slot):
    if type(document) is not dict or type(document.get('schema')) is not int or document['schema'] != 1:
        raise ValueError('unrecognized observer document')
    instance, epoch = document.get('observer_instance'), document.get('cam_epoch')
    if not token(instance) or not token(epoch, generation=True):
        raise ValueError('observer instance or binding publication epoch unavailable')
    rows = document.get('positive_bindings')
    if type(rows) is not list or len(rows) > 128:
        raise ValueError('invalid positive binding list')
    slots = {}
    for row in rows:
        if type(row) is not dict:
            raise ValueError('invalid binding')
        index = number(row.get('flow'), 127)
        gem = number(row.get('gem'), 4095)
        version = row.get('version')
        if index in slots or not token(version, generation=True) or version > epoch:
            raise ValueError('duplicate slot or invalid binding version')
        slots[index] = (gem, version)
    if slot not in slots:
        raise ValueError('requested slot has no positive binding in this observation')
    gem, version = slots[slot]
    if sum(other == gem for other, _ in slots.values()) != 1:
        raise ValueError('multiple observed slots claim this GEM')
    return instance, epoch, gem, version


def assess(before, sample, after, pon_port):
    slot = input_index(sample, pon_port)
    prior = binding(before, slot)
    if binding(after, slot) != prior:
        raise ValueError('observer, generation or selected slot changed')
    _, epoch, gem, version = prior
    return dict(result='positive-cam-binding', input_index=slot, gem=gem,
                cam_epoch=epoch, slot_version=version)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('before', 'sample', 'after'):
        p.add_argument(name, type=Path)
    p.add_argument('--pon-port', type=int, required=True, help='independently established PON ingress')
    args = p.parse_args()
    try:
        result = assess(json.loads(args.before.read_text()), args.sample.read_text(),
                        json.loads(args.after.read_text()), args.pon_port)
    except (OSError, TypeError, ValueError) as exc:
        p.exit(2, f'inconclusive: {exc}\n')
    print(json.dumps(result, sort_keys=True))
