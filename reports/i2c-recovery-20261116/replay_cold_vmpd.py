#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare synthetic community VMPD traces with pinned original instructions."""
import argparse
import hashlib
import json
from pathlib import Path
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('module', 'kernel', 'modern-traces', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    oracle = Path(__file__).resolve().parents[1] / 'optical-path-replay-20261114'
    for entry in json.loads((oracle / 'oracle-files.json').read_text())['files']:
        data = (oracle / entry['path']).read_bytes()
        assert len(data) == entry['bytes'] and hashlib.sha256(data).hexdigest() == entry['sha256']
    sys.path.insert(0, str(oracle / 'oracle'))
    from rtl8290b_stock_trace import StockTrace
    lock = json.loads((oracle / 'oracle-lock.json').read_text())
    lock['optical_module']['path'] = str(args.module.resolve())
    lock['stock_timing']['stock']['path'] = str(args.kernel.resolve())
    modern = json.loads(args.modern_traces.read_text())
    registers = bytearray(1024)
    registers[0x30e:0x311] = (4000).to_bytes(3, 'big')
    registers[0x24a], registers[0x24b] = 0x62, 0xa3
    cases = [('all_valid', [4000] * 20, 1200),
             ('one_empty', [4000] * 10 + [0] + [8000] * 9, 1680),
             ('all_empty', [0] * 20, 0),
             ('first_empty', [0] + [8000] * 19, 2280)]
    results = []
    for name, signals, expected in cases:
        reads = {0x30b + j: [v.to_bytes(3, 'big')[j] for v in signals] for j in range(3)}
        model = StockTrace(lock)
        returned, trace, _ = model.run('rtl8290b_vmpdCal_get', bytes(1566),
                                      registers=registers, args=(20, 0x80002000, 0, 0), reads=reads)
        assert returned == 0 and model.memory(0x80002000, 4) == expected
        # Exclude the owner's surrounding saved-DAC operations and final
        # 0x24a restoration. The stock helper contains neither bracket.
        assert [list(row) for row in trace] == modern[name][2:-3], name
        results.append({'case': name, 'synthetic_output': expected,
                        'bus_operations': len(trace), 'complete_byte_trace_matches': True})
    report = {'status': 'PASS_EXACT_SYNTHETIC_REPLAY',
              'module_sha256': lock['optical_module']['sha256'],
              'stock_kernel_sha256': lock['stock_timing']['stock']['sha256'],
              'cases': results,
              'scope': 'Pinned original instruction model, synthetic register values and modeled peripheral/OS services. Original model files verified unchanged. No real calibration values, target-code execution or hardware access. The community separately rejects an unusable aggregate after restoring its owner bracket.'}
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print('PASS: all four complete synthetic helper traces match.')


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Assertions must remain enabled')
    main()
