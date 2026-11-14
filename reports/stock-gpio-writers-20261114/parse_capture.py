"""Check private dual-observer UART evidence without exporting I2C payloads."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import subprocess
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('capture', type=Path)
parser.add_argument('--output', type=Path, required=True,
                    help='Private output directory; full I2C records stay here')
args = parser.parse_args()
os.umask(0o077)
args.output.mkdir(parents=True, exist_ok=True)
prior_parser = Path(__file__).resolve().parent.parent / 'stock-window-20261114/parse_window.py'
result = subprocess.run([sys.executable, str(prior_parser), str(args.capture),
                         '--output', str(args.output)], check=True, capture_output=True)
(args.output / 'window-parser-output.txt').write_bytes(result.stdout)
text = args.capture.read_bytes().decode('ascii', 'replace')
assert re.search(r'^HG1WINDOW gpio_close=0\r?$', text, re.M)
assert len(re.findall(r'^HG1GPIO_END\r?$', text, re.M)) == 1

decimal = {'calls', 'reserved', 'complete', 'dropped', 'pending', 'hz',
           'n', 'enter', 'leave', 'op', 'pin', 'value', 'ret'}
pairs = {'tick', 'data', 'dir', 'select0', 'select1', 'io_mode'}


def fields(line):
    values = {}
    for field in line.split():
        key, value = field.split('=', 1)
        assert key not in values
        if key in pairs:
            values[key] = [int(x, 16) for x in value.split('/')]
            assert len(values[key]) == 2
        else:
            values[key] = int(value, 10 if key in decimal else 16)
    return values


headers = re.findall(r'^HG1GPIO (calls=.*)\r?$', text, re.M)
assert len(headers) == 1
header = fields(headers[0])
assert header['conflicts'] == header['dropped'] == header['pending'] == 0
assert header['hz'] == 100
assert 'HG1GPIO incomplete' not in text
rows = [fields(x) for x in re.findall(r'^HG1GPIO (n=.*)\r?$', text, re.M)]
assert len(rows) == header['calls'] == header['reserved'] == header['complete']
assert [r['n'] for r in rows] == list(range(1, len(rows) + 1))
orders = []
for row in rows:
    assert row['op'] in (3, 4, 5) and row['enter'] < row['leave']
    assert (row['tick'][1] - row['tick'][0]) % 2**32 < 2**31
    orders += [row['enter'], row['leave']]
assert sorted(orders) == list(range(1, 2 * len(rows) + 1))

window = json.loads((args.output / 'parsed-private.json').read_text())
operations = {3: 'gpio_databit_set', 4: 'gpio_mode_set', 5: 'gpio_state_set'}
kernel_range_calls = [r['n'] for r in rows if 0x80000000 <= r['caller'] < 0x80981fc0]
gpio0_setters = [r['n'] for r in rows if r['op'] == 3 and r['pin'] == 0]
gpio0_transitions = []
for row in window['rows']:
    if (row['data'][0] ^ row['data'][1]) & 1:
        gpio0_transitions.append({'call': row['n'], 'phase': row['phase'],
            'gpio0_before': row['data'][0] & 1, 'gpio0_after': row['data'][1] & 1,
            'ticks_since_window_start': [(x - window['header']['start']) % 2**32
                                        for x in row['tick']]})

report = dict(status='PASS_COMPLETE_GLOBAL_GPIO_CAPTURE', header=header,
    operation_counts=dict(Counter(operations[r['op']] for r in rows)),
    caller_addresses=sorted({hex(r['caller']) for r in rows}),
    calls_with_return_address_in_kernel_image=kernel_range_calls,
    gpio0_data_setter_calls=gpio0_setters,
    gpio0_transitions_inside_optical_sdk_calls=gpio0_transitions,
    wrapped_optical_calls=len(window['rows']),
    mapper_closed_without_ownership_conflicts=True,
    failed_gpio_calls=[r['n'] for r in rows if r['ret']],
    original_initializer_return=window['header']['result'],
    no_flash_write_by_observer=True,
    no_peripheral_write_added_by_observer=True,
    full_i2c_log_private=True, fibre_connected=False,
    limitations=['Only GPIO data, direction and enable mapper callbacks are covered.',
                 'Direct DAL or BSP calls and raw memory stores bypass these callbacks.',
                 'Mapper-root replacement or temporary callback changes during the window are not continuously monitored.',
                 'Return-address ranges alone are not complete call-stack attribution.',
                 'Snapshots and instrumentation perturb timing; jiffies resolve 10 ms.',
                 'No voltage, optical power, O5 or service traffic was measured.'])
(args.output / 'gpio-result.json').write_text(json.dumps(report, indent=2) + '\n')
(args.output / 'gpio-rows.json').write_text(json.dumps({'header': header, 'rows': rows}, indent=2) + '\n')
print(json.dumps(report, indent=2))
