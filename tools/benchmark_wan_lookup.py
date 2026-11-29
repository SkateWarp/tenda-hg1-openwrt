#!/usr/bin/env python3
"""Count WAN service-table reads and QEMU single-step blocks for the production lookup."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile


CASES = {
    'empty': ([], 100, 0),
    'primary_miss_four_services': ([(vid << 8) | i for i, vid in enumerate((200, 300, 400, 500), 4)], 100, 0),
    'first_hit': ([(200 << 8) | 4], 200, 4),
    'hit_after_retired_slot': ([1 << 31, (400 << 8) | 5], 400, 5),
    'miss_after_retired_slot': ([1 << 31, (400 << 8) | 5], 100, 0),
    'last_hit_full_table': ([((200 + i) << 8) | 4 for i in range(64)], 263, 4),
    'miss_full_table': ([((200 + i) << 8) | 4 for i in range(64)], 100, 0),
}


def benchmark(source, cc, runtime, temp, qemu, retired_word):
    text = source.read_text()
    start = text.index('u8 luna_gpon_svc_flow(int vid)\n{')
    body = text[start:text.index('\n}\n', start) + 3]
    records = {}
    for case, (table, needle, expected) in CASES.items():
        values = ', '.join(hex(retired_word if value == 1 << 31 else value)
                           for value in table) or '0'
        harness = temp / 'lookup.c'
        harness.write_text('''typedef unsigned char u8;
typedef unsigned int u32;
#define LUNA_SVC_VIDS 64
static u32 luna_svc_vid_flow[LUNA_SVC_VIDS] = { VALUES };
static volatile int needle = NEEDLE;
#ifdef COUNT_READS
static unsigned int reads;
#define READ_ONCE(x) (reads++, *(volatile const u32 *)&(x))
#else
#define READ_ONCE(x) (*(volatile const u32 *)&(x))
#endif
__attribute__((noinline,noclone))
BODY
int main(void) {
    if (luna_gpon_svc_flow(needle) != EXPECTED) return 125;
#ifdef COUNT_READS
    return reads;
#else
    return 0;
#endif
}
'''.replace('VALUES', values).replace('NEEDLE', str(needle)).replace('EXPECTED', str(expected)).replace('BODY', body))
        binary = temp / 'lookup'
        flags = ['-Os', '-static', '-nostdlib', '-ffreestanding', '-fno-builtin',
                 '-fno-stack-protector', '-fno-pic', '-mno-abicalls', '-G0',
                 '-Wl,-e,_start', '-Wl,--section-start=.bss=0x500000', '-msoft-float',
                 '-mips32', '-mfix-rlx', '-mno-branch-likely', '-fno-schedule-insns2',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
        cmd = [str(cc), *flags, str(harness), str(runtime), '-lgcc', '-o', str(binary)]
        subprocess.run([*cmd, '-DCOUNT_READS'], check=True)
        counted = subprocess.run([qemu, '-cpu', '4Kc', str(binary)], timeout=5)
        if counted.returncode not in range(65):
            raise ValueError(f'{case} failed its flow or read-count check')
        subprocess.run(cmd, check=True)
        symbols = subprocess.check_output(['nm', '-S', str(binary)], text=True)
        match = re.search(r'(?m)^([0-9a-f]+) ([0-9a-f]+) T luna_gpon_svc_flow$', symbols)
        if match is None:
            raise ValueError("The target binary has no sized WAN lookup symbol")
        address, size = (int(v, 16) for v in match.groups())
        trace = temp / 'qemu.log'
        subprocess.run([qemu, '-cpu', '4Kc', '-singlestep', '-d', 'exec,nochain',
                        '-dfilter', f'{address:#x}+{size:#x}', '-D', str(trace),
                        str(binary)], check=True, timeout=5)
        blocks = re.findall(r'Trace \d+: \S+ \[[^/]*/([0-9a-f]+)/', trace.read_text())
        entries = sum(address <= int(pc, 16) < address + size for pc in blocks)
        if not entries:
            raise RuntimeError('No single-step lookup blocks recorded')
        records[case] = dict(reads=counted.returncode, qemu_blocks=entries)
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reference', type=Path, help='Original prepared luna_gpon.c')
    parser.add_argument('candidate', type=Path, help='Candidate prepared luna_gpon.c')
    parser.add_argument('--cc', required=True, type=Path, help='HG1 MIPS OpenWrt target compiler')
    parser.add_argument('--qemu', default='qemu-mips')
    args = parser.parse_args()
    runtime = Path(__file__).resolve().parents[1] / 'overlay/tools/tenda-hg1/mips_test_runtime.c'
    with tempfile.TemporaryDirectory(prefix='hg1-wan-lookup-') as temp:
        result = {name: benchmark(path, args.cc.resolve(), runtime, Path(temp), args.qemu, retired_word)
                  for name, path, retired_word in [('reference', args.reference, 0),
                                                   ('candidate', args.candidate, 1 << 31)]}
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
