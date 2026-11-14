#!/usr/bin/env python3
"""Replay two stock autoDisTx branches and I/O error exits in a local model."""
import argparse
import hashlib
import json
from pathlib import Path
import sys


BASE = 0x80000000
ENTRY = 0x8015524c
BODY = 0x8013ce78
GPIO = 0x8015df40
EXTRA = (
    (ENTRY, 40, '6591b59e77f877f3093f6099c297af518d66bef8c694af19a5fd1b1637f61521'),
    (BODY, 276, '8678e8fd55583d85d1a089802ec603ee87a4015a347dc40ad4f1218dfc1e09ce'),
    (GPIO, 40, 'cf6e6ac706f6afeabec6194aa1a0707aaff49c93fcfeab7ffa5d15c01e67b68b'),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    sys.path.insert(0, str(args.reference_root.resolve() / 'tools'))
    from gpon_mode_audit import FUNCTIONS, ModeAudit

    audit = ModeAudit()
    for address, size, digest in EXTRA:
        offset = address - BASE
        if hashlib.sha256(audit.data[offset:offset + size]).hexdigest() != digest:
            raise ValueError('Stock instruction span differs at ' + hex(address))
        audit.code.update({pc: audit.words(pc, 1)[0]
                           for pc in range(address, address + size, 4)})
    for slot, destination in ((0x80923214, BODY), (0x809236f8, 0x80146fec)):
        if audit.words(slot, 1) != (destination,):
            raise ValueError('Stock mapper slot differs at ' + hex(slot))
        audit.constants[slot] = destination

    # Use the existing instruction interpreter and its HAL initialization.
    # The mode harness has a fixed set of admitted operations, so borrow one
    # unused entry during the replay and restore it after the local checks.
    old_entry = FUNCTIONS['sid_binding']
    FUNCTIONS['sid_binding'] = (ENTRY, EXTRA[0][1])
    results = []
    try:
        for state, pin, select_address in ((1, 13, 0x48), (0, 34, 0x4c), (2, 34, 0x4c)):
            for seed in (0, 0xffffffff):
                expected = [
                    (0x70526c, 0),
                    (0x23018, (seed & ~(1 << 19)) | ((state == 1) << 19)),
                    (0x22090, seed & ~0xc0),
                    (0x22090, (seed & ~0x8c0) | ((state == 1) << 11)),
                    (select_address, seed & ~(1 << (pin % 32))),
                ]
                good = audit.run(operation='sid_binding', args=[state], seed=seed)
                writes = [tuple(event[1:]) for event in good['trace'] if event[0] == 'write']
                if good['return'] != 0 or writes != expected or len(good['trace']) != 9:
                    raise ValueError('Unexpected successful modeled branch')
                results.append({
                    'input': state, 'initial_word': hex(seed), 'gpio_select_pin': pin,
                    'gpio_select_value': 0, 'return': good['return'],
                    'write_requests': [[hex(address), hex(value)] for address, value in writes],
                    'fault_cases': [],
                })
                for step in range(1, len(good['trace']) + 1):
                    failure = audit.run(operation='sid_binding', args=[state],
                                        seed=seed, fault=step)
                    if (failure['return'] == 0 or
                            failure['trace'] != good['trace'][:step] or
                            failure['stopped'] is not None):
                        raise ValueError('Unexpected failure continuation')
                    results[-1]['fault_cases'].append({
                        'failed_io': step, 'trace_events': len(failure['trace']),
                        'return': failure['return'],
                    })
    finally:
        FUNCTIONS['sid_binding'] = old_entry
    report = {
        'status': 'PASS',
        'stock_sha256': audit.report['stock_sha256'],
        'successful_cases': len(results),
        'io_failure_cases': sum(len(row['fault_cases']) for row in results),
        'cases': results,
        'scope': 'Pinned stock wrapper, DAL, GPIO selection, register addressing and field insertion execute as MIPS instructions. I/O reads, writes and failures exist in a software model only.',
        'limits': ['Invocation is deliberately selected by the harness.',
                   'No timing, physical GPIO, optical output, or normal boot inference follows.'],
    }
    with args.output.open('x') as stream:
        stream.write(json.dumps(report, indent=2) + '\n')
    print('Passed', report['successful_cases'], 'successful cases and',
          report['io_failure_cases'], 'I/O fault cases.')


if __name__ == '__main__':
    main()
