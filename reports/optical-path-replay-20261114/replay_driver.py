#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Replay pinned optical instructions against a private captured bus sequence.

No hardware, network or target executable is accessed. The result omits the
calibration, bus values and derived optical measurements.
"""
import argparse
import hashlib
import json
from pathlib import Path
import resource
import subprocess
import sys

ROOT = Path(__file__).resolve().parent


def arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('module', 'kernel', 'trace', 'parameters', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--native-replay', type=Path,
                        help='Optional host-compiled modern sequence comparison harness')
    return parser.parse_args()


class Recorder(list):
    def __init__(self, owner, kind):
        super().__init__()
        self.owner = owner
        self.kind = kind

    def append(self, item):
        self.owner.attribution[self.kind].append([dict(f) for f in self.owner.frames])
        super().append(item)


def replay_model(base):
    class Replay(base):
        def __setattr__(self, key, value):
            if key in ('trace', 'scheduler_waits') and isinstance(value, list) and not value:
                if key == 'trace':
                    self.frames = []
                    self.attribution = {'trace': [], 'scheduler_waits': []}
                value = Recorder(self, key)
            super().__setattr__(key, value)

        def where(self, pc):
            address, name = max((a, n) for n, a in self.functions.items() if a <= pc)
            return name + '+0x%x' % (pc - address)

        def instruction(self, pc):
            returns = [i for i, f in enumerate(self.frames) if f['return_address'] == pc]
            if returns:
                del self.frames[min(returns):]
            word = self.code[pc]
            call = word >> 26 == 3 or (word >> 26 == 0 and word & 63 == 9)
            outcome = super().instruction(pc)
            if call:
                target = self.hooks.get(outcome[1])
                if target is None:
                    target = self.where(outcome[1]) if outcome[1] in self.code else hex(outcome[1])
                self.frames.append(dict(call=self.where(pc), target=target, return_address=pc + 8))
            return outcome
    return Replay


def event(row):
    assert row['op'] in (1, 2) and row['a'] == 1 and row['ret'] == 0 and row['valid']
    # These slave addresses map the module's four 256-byte register banks.
    address = {0x50: 0, 0x51: 0x100, 0x54: 0x200, 0x55: 0x300}[row['b']] + row['c']
    return ('R' if row['op'] == 1 else 'W', address, row['value'])


def reads(group):
    result = {}
    for row in group:
        operation, register, value = event(row)
        if operation == 'R':
            result.setdefault(register, []).append(value)
    return result


def public_chain(frames):
    return [{k: v for k, v in f.items() if k != 'return_address'} for f in frames]


def main():
    if not __debug__:
        raise RuntimeError('Assertions must remain enabled for this evidence replay')
    args = arguments()
    inventory = json.loads((ROOT / 'oracle-files.json').read_text())
    for record in inventory['files']:
        data = (ROOT / record['path']).read_bytes()
        assert len(data) == record['bytes'] and hashlib.sha256(data).hexdigest() == record['sha256']
    sys.path.insert(0, str(ROOT / 'oracle'))
    from rtl8290b_stock_trace import StockTrace
    Replay = replay_model(StockTrace)
    lock = json.loads((ROOT / 'oracle-lock.json').read_text())
    lock['optical_module']['path'] = str(args.module.resolve())
    lock['stock_timing']['stock']['path'] = str(args.kernel.resolve())
    rows = json.loads(args.trace.read_text())['rows']
    data = args.parameters.read_bytes()
    assert len(data) == 1566 and len(rows) == 1956
    assert [r['n'] for r in rows] == list(range(1, 1957))
    assert all(r['ret'] == 0 for r in rows)
    init = [r for r in rows if r['ctx'] == rows[0]['ctx'] and r['op'] in (1, 2)]
    starts = [i + 2 for i in range(len(init) - 2)
              if event(init[i])[:2] == ('R', 0x230)
              and event(init[i + 1]) == ('W', 0x230, 0x80)
              and event(init[i + 2])[:2] == ('R', 0x24b)]
    assert len(starts) == 1
    calibration = init[starts[0]:starts[0] + 364]
    model = Replay(lock)
    result, observed, _ = model.run('rtl8290b_vmpdCal_get', data,
                                    args=(20, 0x80002000, 0, 0), reads=reads(calibration))
    assert result == 0 and list(observed) == [event(r) for r in calibration]
    vmpd = model.memory(0x80002000, 4)
    groups = {}
    for row in rows:
        groups.setdefault(row['ctx'], []).append(row)
    matching = [g for g in groups.values() if len(g) == 255]
    assert len(matching) == 1
    ddmi = matching[0]
    model = Replay(lock)
    selected_words = {
        '_rtl8290b_vmpd12_get': {0x120: 0x16600004, 0x128: 0xae000000, 0x130: 0x2402ffff},
        'rtl8290b_txPower2_get': {0x108: 0x0040f809, 0x114: 0x8fa30014,
                                0x118: 0x2402055e, 0x124: 0x00731823},
    }
    for name, words in selected_words.items():
        for offset, expected in words.items():
            assert model.code[model.functions[name] + offset] == expected
    _, observed, _ = model.run('update_ddmi', data, args=(1, 0, 0, 0),
                              reads=reads(ddmi), vmpd_value=vmpd, fsu_pending=True)
    # Match writes as well as the supplied read replies, without exporting either.
    assert list(observed) == [event(r) for r in ddmi]
    selected = []
    for number in (1654, 1657):
        index = next(i for i, r in enumerate(ddmi) if r['n'] == number)
        row = ddmi[index]
        selected.append(dict(call=number, operation=observed[index][0],
                             register=hex(observed[index][1]), ddmi_event_index=index,
                             source_chain=public_chain(model.attribution['trace'][index]),
                             gpio0=[v & 1 for v in row['data']], ticks=row['tick']))
    waits = []
    for index, (point, ticks) in enumerate(model.scheduler_waits):
        if any(row['ddmi_event_index'] == point for row in selected):
            waits.append(dict(before_ddmi_event_index=point, ticks=ticks,
                              source_chain=public_chain(model.attribution['scheduler_waits'][index])))
    report = dict(status='PASS_EXACT_PRIVATE_TRACE_REPLAY',
                  scope='Pinned optical algorithm instructions replay observed reads; peripheral and OS functions remain modeled. No hardware access.',
                  calibration_helper_operations_matched=364, ddmi_operations_matched=len(observed),
                  all_read_and_write_values_matched=True, vmpd_derived_from_same_capture=True,
                  unit_parameters_or_results_exported=False, selected_calls=selected, selected_waits=waits,
                  original_interpreter_sha256=inventory['files'][0]['sha256'],
                  gpio_writer_identified=False)
    report['zero_tx_contract'] = dict(
        callee='_rtl8290b_vmpd12_get', zero_output_store_offset='0x128',
        zero_path_return=-1, caller='rtl8290b_txPower2_get',
        caller_continues_with_zero_output=True, caller_overwrites_return_at='0x118',
        first_observed_tx_accumulator_is_zero=all(event(r)[2] == 0 for r in ddmi[14:17]),
        note='The negative helper return is ignored by the original caller. This is separate from cold VMPD calibration.')
    if args.native_replay:
        payload = data + vmpd.to_bytes(4, 'big')
        payload += b''.join(bytes([1 if op == 'R' else 2]) + reg.to_bytes(2, 'big') + bytes([value])
                            for op, reg, value in observed)
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        completed = subprocess.run([str(args.native_replay.resolve())], input=payload,
                                   capture_output=True, timeout=10, cwd=args.output.parent)
        if completed.returncode:
            with args.output.with_suffix('.native.log').open('xb') as stream:
                stream.write(completed.stderr)
            raise RuntimeError('Modern sequence comparison failed; exit %d; private input suppressed'
                               % completed.returncode)
        native = json.loads(completed.stdout)
        assert native['matched_operations'] == 255 and native['fsu_pending']
        assert native['requested_delay_us'] == sum(t * 10000 for _, t in model.scheduler_waits)
        assert native['delay_calls'] == len(model.scheduler_waits) and not model.delays
        report['modern_sequence_comparison'] = native
    with args.output.open('x') as stream:
        json.dump(report, stream, indent=2)
        stream.write('\n')
    print('PASS: 364 calibration and 255 DDMI operations match; private values omitted.')


if __name__ == '__main__':
    main()
