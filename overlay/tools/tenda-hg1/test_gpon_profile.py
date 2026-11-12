#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Host-only comparison of the compiled HG1 receiver recipe to pinned stock.

The independent interpreter executes V26 MIPS instructions with modeled I/O.
No target program or hardware operation is invoked. The archived source repo
and its hash-locked firmware are required; no private firmware is copied here.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/tenda_hg1_gpon_profile.h'
REGS = {0x701040, 0x701014, 0x70101c, 0x704098, 0x704080,
        0x701208, 0x701204, 0x70409c, 0x7040a0}


def compile_recipe():
    with tempfile.TemporaryDirectory(prefix='hg1-rx-profile-') as td:
        path = Path(td)
        (path / 'linux').mkdir()
        (path / 'linux/types.h').write_text('#include <stdint.h>\ntypedef uint32_t u32;\n')
        (path / 'read.c').write_text('''#include <stdio.h>
#include "tenda_hg1_gpon_profile.h"
int main(void) {
    unsigned i;
    _Static_assert(sizeof(tenda_hg1_gpon_rx_fields) /
                   sizeof(tenda_hg1_gpon_rx_fields[0]) == HG1_GPON_RX_COUNT,
                   "recipe count differs");
    for (i = 0; i < HG1_GPON_RX_COUNT; ++i) {
        const struct tenda_hg1_gpon_rx_field *f = &tenda_hg1_gpon_rx_fields[i];
        printf("%x %x %x\\n", f->reg, f->mask, f->value);
    }
    return 0;
}
''')
        subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-I', str(path), '-I', str(HEADER.parent),
                        str(path / 'read.c'), '-o', str(path / 'read')], check=True)
        out = subprocess.check_output([str(path / 'read')], text=True)
    return [tuple(int(v, 16) for v in line.split()) for line in out.splitlines()]


def compare_projection(recipe, run):
    """Compare order/owned values and simulate RMW against independent final state."""
    if run['stop_pc'] != 0x8018c084 or run['last_call_return'] != 0:
        return False
    start = run['configuration_start']
    writes = [e for e in run['io'][start['io_count']:]
              if e['kind'] == 'write' and e['offset'] in REGS]
    if len(recipe) != 24 or len(writes) != 24:
        return False
    modeled = dict(start['registers'])
    for index, ((relative, mask, value), event) in enumerate(zip(recipe, writes)):
        reg = relative + 0x700000
        observed_mask = ((1 << event['width']) - 1) << event['bit']
        observed_value = (event['value'] << event['bit']) & observed_mask
        # Stock's LOS setter performs a whole-word RMW owning only low five bits.
        if index == 0:
            if event['offset'] != 0x701040 or event['width'] != 32:
                return False
            observed_mask = 0x1f
            observed_value &= observed_mask
        if ((reg, mask, value) != (event['offset'], observed_mask, observed_value)
                or value & ~mask or not mask or event['failed']):
            return False
        modeled[reg] = (modeled[reg] & ~mask) | value
    return all(modeled[reg] == run['registers'][reg] for reg in REGS)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--evidence-repo', type=Path, default=Path('/home/anyelo/rtl9602c-linux'))
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.evidence_repo / 'tools'))
    from gpon_constructor_audit import ConstructorAudit
    recipe = compile_recipe()
    audit = ConstructorAudit()
    results = []
    for seed in (0, 0xffffffff, 0xa5a55a5a):
        run = audit.run(configuration=True, seed=seed)
        results.append({'name': 'stock_receiver_projection', 'initial_word': hex(seed),
                        'pass': compare_projection(recipe, run),
                        'receiver_writes': 24, 'instruction_steps': run['instruction_steps']})
    changes = {'crc_disabled': (6, (0x101c, 0x400, 0)),
               'neighbor_mask_widened': (3, (0x1014, 0x1e, 0)),
               'wrong_timeout': (10, (0x4098, 0x1f, 15))}
    for name, (index, replacement) in changes.items():
        bad = list(recipe)
        bad[index] = replacement
        results.append({'name': 'reject_' + name, 'pass': not compare_projection(bad, run)})
    bad = list(recipe)
    bad[12], bad[13] = bad[13], bad[12]
    results.append({'name': 'reject_reordered_pti', 'pass': not compare_projection(bad, run)})
    lock = json.loads((args.evidence_repo / 'config/gpon-constructor-lock.json').read_text())
    report = {'schema': 1, 'pass': all(r['pass'] for r in results), 'checks': results,
              'recipe_sha256': hashlib.sha256(HEADER.read_bytes()).hexdigest(),
              'stock_sha256': lock['stock']['sha256'],
              'scope': 'V26 receiver projection, host compiler and instruction interpreter',
              'limits': ['V21/V22 kernel sequence not instruction-traced',
                         'physical I/O, register reset state and optical safety not tested',
                         'not complete mode/reset/inventory/upstream/AES/automatic initialization',
                         'identity and OMCI UNI inventories not inferred']}
    encoded = json.dumps(report, indent=2, sort_keys=True) + '\n'
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(encoded)
    sys.stdout.write(encoded)
    return 0 if report['pass'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
