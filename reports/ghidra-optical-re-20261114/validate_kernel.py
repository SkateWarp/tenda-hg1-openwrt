#!/usr/bin/env python3
"""Check bounded Ghidra stock-kernel exports against the pinned flat image."""
import argparse
import csv
import hashlib
import json
from pathlib import Path

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parent)
    parser.add_argument('--exports', default='stock-gpio-v3')
    parser.add_argument('--report', default='kernel-validation-v3.json')
    parser.add_argument('--manifest', default='kernel-input-manifest.json')
    parser.add_argument('--signatures', type=int, default=17)
    args = parser.parse_args()
    r = args.root
    manifest = json.loads((r/args.manifest).read_text())
    raw = (r/'inputs/stock-kernel.bin').read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    if digest != manifest['stock']['sha256']:
        raise ValueError('Stock kernel fingerprint mismatch')
    base = int(manifest['stock']['base_address'], 0)
    rows = []
    for f in manifest['function_spans']:
        start = int(f['address'], 0)
        if hashlib.sha256(raw[start-base:start-base+f['size']]).hexdigest() != f['sha256']:
            raise ValueError('Function span fingerprint mismatch')
        covered, mismatch = set(), 0
        with (r/args.exports/(f['name']+'.asm.tsv')).open() as stream:
            for i in csv.DictReader(stream, delimiter='\t'):
                a = int(i['analysis_address'], 16)
                b = bytes.fromhex(i['relocated_bytes'])
                covered.update(range(a, a+len(b)))
                mismatch += raw[a-base:a-base+len(b)] != b
        rows.append(dict(name=f['name'], bytes=f['size'], covered=len(covered),
                         mismatches=mismatch,
                         exact_coverage=covered == set(range(start, start+f['size']))))
    report = dict(input_sha256=digest, exports=args.exports, functions=rows,
                  all_bytes_match=all(x['mismatches']==0 and x['exact_coverage'] for x in rows),
                  explicit_signatures_applied=args.signatures,
                  limitations='Analyst-assigned function labels and bounds. Stock virtual addresses preserved, not current modern-kernel locations. Bytes and coverage checked, not electrical or MMIO semantics.')
    (r/args.report).write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({'all_bytes_match':report['all_bytes_match'], 'functions':len(rows)}))
    raise SystemExit(0 if report['all_bytes_match'] else 1)

if __name__ == '__main__':
    main()
