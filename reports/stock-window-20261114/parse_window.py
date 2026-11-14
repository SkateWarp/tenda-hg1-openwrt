"""Validate private UART evidence and export only an explicit safe subset."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re

parser = argparse.ArgumentParser(description='Validate a private stock-window UART capture and write reviewed metadata.')
parser.add_argument('capture', type=Path)
parser.add_argument('--output', type=Path, required=True, help='Private output directory: the full decoded capture remains private')
args = parser.parse_args()
ROOT = args.output.resolve()
ROOT.mkdir(parents=True, exist_ok=True)
RAW = args.capture
text = RAW.read_bytes().decode('ascii', 'replace')
assert re.search(r'^MODULE_RETURN=0\r?$', text, re.M)
assert re.search(r'^STOCK_WINDOW_LOAD_END\r?$', text, re.M)
assert len(re.findall(r'^HG1WINDOW_END\r?$', text, re.M)) == 1
assert not re.search(r'Kernel panic|Oops:|Call Trace:', text)

decimal = {'result', 'calls', 'reserved', 'complete', 'dropped', 'pending', 'hz',
           'n', 'enter', 'leave', 'phase', 'op', 'valid', 'ret'}
pairs = {'tick', 'data', 'dir', 'select0', 'select1', 'io_mode'}
def fields(line):
    result = {}
    for field in line.split():
        key, value = field.split('=', 1)
        assert key not in result
        if key in pairs:
            result[key] = [int(x, 16) for x in value.split('/')]
            assert len(result[key]) == 2
        else:
            result[key] = int(value, 10 if key in decimal else 16)
    return result

headers = re.findall(r'^HG1WINDOW (result=.*)\r?$', text, re.M)
assert len(headers) == 1
header = fields(headers[0])
assert header['result'] == 0 and header['hz'] == 100
pads = re.findall(r'^HG1WINDOW pads (.*)\r?$', text, re.M)
assert len(pads) == 1
pads = fields(pads[0])
rows = [fields(x) for x in re.findall(r'^HG1WINDOW (n=.*)\r?$', text, re.M)]
assert header['dropped'] == header['pending'] == 0
assert header['calls'] == header['reserved'] == header['complete'] == len(rows)
assert 'HG1WINDOW incomplete' not in text
assert [r['n'] for r in rows] == list(range(1, len(rows) + 1))
orders = []
for row in rows:
    assert row['enter'] < row['leave']
    assert row['phase'] in (0, 1) and 1 <= row['op'] <= 17
    assert row['valid'] in (0, 1)
    assert (row['tick'][1] - row['tick'][0]) % 2**32 < 2**31
    orders += [row['enter'], row['leave']]
assert sorted(orders) == list(range(1, 2 * len(rows) + 1))
assert [r['enter'] for r in rows] == sorted(r['enter'] for r in rows)

names = ['i2c_read', 'i2c_write', 'gpio_databit_set', 'gpio_mode_set',
         'gpio_state_set', 'gpio_intr_set', 'i2c_init', 'i2c_enable_set',
         'i2c_enable_get', 'i2c_width_set', 'i2c_width_get', 'i2c_clock_set',
         'i2c_clock_get', 'irq_gpioISR_register', 'irq_gpioISR_unregister',
         'mem32_read', 'mem32_write']
operations = {str(i): name for i, name in enumerate(names, 1)}
counts = {str(phase): dict(Counter(operations[str(r['op'])]
          for r in rows if r['phase'] == phase)) for phase in (0, 1)}
overlaps = []
opened = set()
events = sorted((r[k], k, r) for r in rows for k in ('enter', 'leave'))
observations = []
last = None
for order, side, row in events:
    if side == 'enter':
        if opened:
            overlaps.append({'call': row['n'], 'active_calls': sorted(opened)})
        opened.add(row['n'])
    else:
        assert row['n'] in opened
        opened.remove(row['n'])
    index = int(side == 'leave')
    current = {key: row[key][index] for key in sorted(pairs - {'tick'})}
    if last is not None:
        changes = {key: [last[key], current[key]] for key in current
                   if (last[key] ^ current[key]) & (1 if key == 'data' else 0xffffffff)}
        if changes:
            # Do not copy calibration data, device addresses or call arguments.
            observations.append({'order': order, 'call': row['n'], 'side': side,
                                 'operation': operations[str(row['op'])],
                                 'phase': row['phase'],
                                 'ticks_since_start': (row['tick'][index] - header['start']) % 2**32,
                                 'register_changes': {k: [hex(x) for x in v] for k, v in changes.items()}})
    last = current
assert not opened

# Only event/mask registers already reviewed in the original module are public.
safe_i2c = {(0x54, 0x59), (0x54, 0x5a), (0x55, 0x81),
            (0x55, 0x84), (0x55, 0x85)}
selected = [r for r in rows if (3 <= r['op'] <= 15 or (r['a'] == 1 and (r['b'], r['c']) in safe_i2c))]
summary = dict(status='PASS_COMPLETE_BOUNDED_STOCK_TRACE', header=header,
               initial_final_pads={k: [hex(x) for x in v] for k, v in pads.items()},
               init_ticks=(header['returned'] - header['start']) % 2**32,
               post_init_ticks=(header['cutoff'] - header['returned']) % 2**32,
               operation_counts_by_phase=counts,
               distinct_thread_info_contexts=len({r['ctx'] for r in rows}),
               overlapping_calls=overlaps,
               failed_operations=[{'call': r['n'], 'operation': operations[str(r['op'])],
                                   'result': r['ret'], 'phase': r['phase']} for r in rows if r['ret']],
               selected_rows=len(selected), pad_observation_changes=observations,
               source_log_is_private=True, source_rows_include_calibration=True,
               peripheral_writes_added_by_observer=False, fibre_connected=False,
               voltage_or_optical_output_measured=False)
(ROOT/'parsed-private.json').write_text(json.dumps({'header': header, 'pads': pads, 'rows': rows}, indent=2)+'\n')
(ROOT/'physical-result.json').write_text(json.dumps(summary, indent=2)+'\n')
(ROOT/'selected-trace.json').write_text(json.dumps({'operations': operations, 'rows': selected}, indent=2)+'\n')
print(json.dumps(summary, indent=2))
