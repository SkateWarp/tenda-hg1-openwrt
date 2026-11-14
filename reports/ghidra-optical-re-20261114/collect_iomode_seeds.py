#!/usr/bin/env python3
"""Collect lexical stock-kernel call candidates, not an exhaustive writer census."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path

BASE = 0x80000000
EXPECTED = '0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d'
TARGETS = {0x80113dc4: 'reg_field_write',
           0x80113b00: 'reg_array_field_write',
           0x80113cdc: 'reg_array_word_write'}


def collect(raw):
    counts, seeds = Counter(), []
    for off in range(0, len(raw) - 7, 4):
        word = int.from_bytes(raw[off:off + 4], 'big')
        if word >> 26 not in (2, 3):
            continue
        pc = BASE + off
        target = ((pc + 4) & 0xf0000000) | ((word & 0x3ffffff) << 2)
        if target not in TARGETS:
            continue
        counts[TARGETS[target]] += 1
        start = max(0, off - 64)
        literals = [BASE + pos for pos in range(start, off + 8, 4)
                    if int.from_bytes(raw[pos:pos + 4], 'big')
                    in (0x24040011, 0x34040011)]
        if not literals:
            continue
        end = min(len(raw), off + 32)
        end -= end % 4
        seeds.append(dict(site=hex(pc), target=hex(target), helper=TARGETS[target],
                          instruction_bytes=raw[off:off + 4].hex(),
                          a0_literal_17_sites=[hex(x) for x in literals],
                          window_start=hex(BASE + start), window_bytes=end - start,
                          window_sha256=hashlib.sha256(raw[start:end]).hexdigest()))
    return dict(counts), seeds


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    args = p.parse_args()
    raw = args.kernel.read_bytes()
    if hashlib.sha256(raw).hexdigest() != EXPECTED:
        raise SystemExit('Pinned stock kernel does not match')
    counts, seeds = collect(raw)
    args.output.mkdir(parents=True, exist_ok=False)
    windows = []
    for seed in seeds:
        start = int(seed['window_start'], 16)
        end = start + seed['window_bytes']
        if windows and start <= windows[-1][1]:
            windows[-1][1] = max(windows[-1][1], end)
        else:
            windows.append([start, end])
    manifest = dict(status='LEXICAL_CANDIDATES_REQUIRE_ASSEMBLY_REVIEW',
                    kernel_sha256=EXPECTED, kernel_bytes=len(raw), base=hex(BASE),
                    scanned='All four-byte-aligned words, including possible data.',
                    raw_helper_jump_matches=counts, candidate_count=len(seeds),
                    selection='A J/JAL to one of three pinned helpers with addiu/ori a0,zero,17 within the preceding 64 bytes or its delay slot.',
                    limits=['No register dataflow or path feasibility is inferred by this collector.',
                            'An intervening assignment or call can invalidate the nearby a0 literal.',
                            'Indirect calls, longer constant propagation, computed register IDs, raw MMIO stores and other helpers are outside this selection.',
                            'A candidate is not a function boundary, executed writer, port gap or causal finding.',
                            'A negative result cannot weaken the unexamined writer hypotheses.'],
                    candidates=seeds,
                    windows=[dict(name='window_%02d' % i, address=hex(start), bytes=end-start,
                                  sha256=hashlib.sha256(raw[start-BASE:end-BASE]).hexdigest())
                             for i, (start, end) in enumerate(windows)])
    (args.output / 'candidates.json').write_text(json.dumps(manifest, indent=2) + '\n')
    (args.output / 'windows.tsv').write_text('name\taddress\tsize\n' + ''.join(
        '%s\t%s\t%d\n' % (w['name'], w['address'], w['bytes']) for w in manifest['windows']))
    print(json.dumps(dict(candidates=len(seeds), windows=len(windows), raw_helper_jump_matches=counts)))


if __name__ == '__main__':
    main()
