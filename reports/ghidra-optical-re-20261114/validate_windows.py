#!/usr/bin/env python3
"""Check private Ghidra window bytes and declared coverage against the stock image."""
import argparse
import csv
import hashlib
import json
from pathlib import Path

EXPECTED = '0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d'
BASE = 0x80000000


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel', 'windows', 'export', 'output'):
        p.add_argument('--' + name, required=True, type=Path)
    a = p.parse_args()
    raw = a.kernel.read_bytes()
    if hashlib.sha256(raw).hexdigest() != EXPECTED:
        raise SystemExit('Pinned kernel hash mismatch')
    expected = set()
    with a.windows.open() as f:
        windows = list(csv.DictReader(f, delimiter='\t'))
    for row in windows:
        start, size = int(row['address'], 0), int(row['size'])
        if start % 4 or size < 4 or size % 4 or not BASE <= start < start + size <= BASE + len(raw):
            raise SystemExit('Invalid declared window')
        for address in range(start, start + size, 4):
            key = (row['name'], address)
            if key in expected:
                raise SystemExit('Duplicate declared window word')
            expected.add(key)
    seen, mismatches, undecoded = set(), [], []
    with a.export.open() as f:
        for row in csv.DictReader(f, delimiter='\t'):
            address = int(row['stock_address'], 16)
            key = (row['window'], address)
            if key in seen or key not in expected:
                raise SystemExit('Duplicate or undeclared exported word')
            seen.add(key)
            data = bytes.fromhex(row['relocated_bytes'])
            offset = address - BASE
            if len(data) != 4 or data != raw[offset:offset + 4]:
                mismatches.append(hex(address))
            if row['instruction'] == '<undecoded>':
                undecoded.append(hex(address))
    missing = sorted(hex(addr) for _, addr in expected - seen)
    result = dict(status='PASS' if not missing and not mismatches else 'FAIL',
                  kernel_sha256=EXPECTED, windows=len(windows), exported_words=len(seen),
                  missing_words=missing, byte_mismatches=mismatches, undecoded_words=undecoded,
                  windows_sha256=hashlib.sha256(a.windows.read_bytes()).hexdigest(),
                  export_sha256=hashlib.sha256(a.export.read_bytes()).hexdigest(),
                  scope='Bytes and declared window coverage only; no function, CFG, execution or completeness proof.')
    with a.output.open('x') as f:
        json.dump(result, f, indent=2)
        f.write('\n')
    print(json.dumps(result))
    raise SystemExit(0 if result['status'] == 'PASS' else 1)


if __name__ == '__main__':
    main()
