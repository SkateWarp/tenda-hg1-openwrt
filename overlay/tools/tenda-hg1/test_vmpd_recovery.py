#!/usr/bin/env python3
"""Check production cold VMPD handling on a synthetic native and MIPS bus."""
import json
import os
from pathlib import Path
import resource
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / 'package/utils/gpon-provision/src'


class VmpdRecovery(unittest.TestCase):
    def test_production_sequence(self):
        with tempfile.TemporaryDirectory(prefix='hg1-vmpd-') as directory:
            tmp = Path(directory)
            sequence = Path(os.environ.get('HG1_VMPD_SEQUENCE', str(SRC / 'hg1_optics_sequence.c')))
            sources = [str(ROOT / 'tools/tenda-hg1/vmpd_recovery_test.c'), str(sequence),
                       str(SRC / 'hg1_optics_io.c')]
            flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                     '-Wno-missing-field-initializers', '-ffunction-sections', '-fdata-sections',
                     '-Wl,--gc-sections', '-I' + str(SRC)]
            def no_core():
                resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            native = tmp / 'native'
            subprocess.run(['cc', '-no-pie', '-fsanitize=address,undefined', *flags,
                            *sources, '-o', str(native)], check=True)
            result = subprocess.run([str(native)], timeout=60,
                                    env=dict(os.environ, HG1_VMPD_TRACE='1'),
                                    capture_output=True, text=True, preexec_fn=no_core)
            if result.returncode:
                sys.stderr.write(result.stderr)
                result.check_returncode()
            traces = {}
            for line in result.stdout.splitlines():
                if line.startswith('CASE '):
                    case = line.split()[1]
                    traces[case] = []
                elif line.startswith('TRACE '):
                    _, kind, reg, value = line.split()
                    traces[case].append([kind, int(reg), int(value)])
                else:
                    print(line)
            self.assertEqual(set(traces), {'all_valid', 'one_empty', 'first_empty', 'all_empty'})
            if os.environ.get('HG1_VMPD_TRACE_OUTPUT'):
                Path(os.environ['HG1_VMPD_TRACE_OUTPUT']).write_text(json.dumps(traces) + '\n')
            cc = ROOT / 'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc'
            mips = tmp / 'mips'
            subprocess.run([str(cc), '-DHG1_VMPD_MIPS', '-static', '-nostdlib', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-fno-pic', '-mno-abicalls',
                            '-G0', '-Wl,-e,_start', '-Wl,--section-start=.bss=0x500000',
                            '-msoft-float', '-mips32', '-mfix-rlx', '-mno-branch-likely',
                            '-fno-schedule-insns2', *flags, *sources,
                            str(ROOT / 'tools/tenda-hg1/mips_test_runtime.c'), '-lgcc', '-o', str(mips)],
                           check=True, env=dict(os.environ, STAGING_DIR=str(ROOT / 'staging_dir/target-mips_mips32_musl')))
            subprocess.run(['qemu-mips', '-cpu', '4Kc', str(mips)], check=True,
                           timeout=60, preexec_fn=no_core)


if __name__ == '__main__':
    unittest.main()
