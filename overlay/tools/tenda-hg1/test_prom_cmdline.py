#!/usr/bin/env python3
"""Run the real PROM parser on synthetic boot arguments, entirely on the host.

Only prom_init_cmdline is extracted; the MMIO initialization is never compiled
or run. CKSEG1ADDR maps synthetic physical/KSEG addresses to host buffers. A
guard page verifies that a full command line does not scan past its capacity.
This checks parser behavior, not physical RAM ownership or a hardware handoff.

Run: python3 tools/tenda-hg1/test_prom_cmdline.py
"""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'target/linux/realtek-luna/files-6.18/arch/mips/realtek-luna/prom.c'

PREAMBLE = r'''
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#define __init
static unsigned long fw_arg0, fw_arg1;
static char arcs_cmdline[64];
static char *table[256];
static const char *arg1, *arg2, *arg3;
static unsigned int aliases;
static uintptr_t alias(unsigned long address)
{
    aliases++;
    switch (address & 0x1fffffffUL) {
    case 0x1000: return (uintptr_t)table;
    case 0x2000: return (uintptr_t)arg1;
    case 0x3000: return (uintptr_t)arg2;
    case 0x4000: return (uintptr_t)arg3;
    default: fprintf(stderr, "Unexpected alias of 0x%lx\n", address); exit(90);
    }
}
#define CKSEG1ADDR(address) alias((unsigned long)(address))
'''

HARNESS = r'''
int main(int argc, char **argv)
{
    const char *expected = "root=31:5 ro";
    int expected_aliases = -1;
    void *guard = MAP_FAILED;
    long page = sysconf(_SC_PAGESIZE);
    if (argc != 2) return 80;
    fw_arg0 = 3; fw_arg1 = 0xa0001000;
    table[0] = NULL;
    table[1] = (char *)(uintptr_t)0xa0002000;
    table[2] = (char *)(uintptr_t)0xa0003000;
    arg1 = "root=31:5"; arg2 = "ro"; arg3 = "";
    if (!strcmp(argv[1], "stock_a")) {
        expected_aliases = 3;
    } else if (!strcmp(argv[1], "stock_b")) {
        arg1 = "root=31:7"; expected = "root=31:7 ro";
    } else if (!strcmp(argv[1], "ordinary_argv0")) {
        table[0] = (char *)(uintptr_t)0x80004000;
        arg3 = "console=ttyS0"; expected = "console=ttyS0 root=31:5 ro";
    } else if (!strcmp(argv[1], "physical")) {
        fw_arg1 = 0x1000; table[1] = (char *)(uintptr_t)0x2000;
        table[2] = (char *)(uintptr_t)0x3000;
    } else if (!strcmp(argv[1], "kseg0")) {
        fw_arg1 = 0x80001000; table[1] = (char *)(uintptr_t)0x80002000;
        table[2] = (char *)(uintptr_t)0x80003000;
    } else if (!strcmp(argv[1], "only_null")) {
        fw_arg0 = 1; expected = ""; expected_aliases = 1;
    } else if (!strcmp(argv[1], "null_table")) {
        fw_arg1 = 0; expected = ""; expected_aliases = 0;
    } else if (!strcmp(argv[1], "unaligned_table")) {
        fw_arg1 += 1; expected = ""; expected_aliases = 0;
    } else if (!strcmp(argv[1], "zero_argc")) {
        fw_arg0 = 0; expected = ""; expected_aliases = 0;
    } else if (!strcmp(argv[1], "negative_argc")) {
        fw_arg0 = (unsigned long)-1; expected = ""; expected_aliases = 0;
    } else if (!strcmp(argv[1], "excessive_argc")) {
        fw_arg0 = 257; expected = ""; expected_aliases = 0;
    } else if (!strcmp(argv[1], "maximum_argc")) {
        memset(table, 0, sizeof(table)); fw_arg0 = 256;
        table[255] = (char *)(uintptr_t)0x2000;
        expected = "root=31:5"; expected_aliases = 2;
    } else if (!strcmp(argv[1], "empty_argument")) {
        table[0] = (char *)(uintptr_t)0x4000;
    } else if (!strcmp(argv[1], "embedded_null")) {
        table[0] = table[1]; table[1] = NULL;
    } else if (!strcmp(argv[1], "preserve_existing")) {
        strcpy(arcs_cmdline, "prior=1"); expected = "prior=1 root=31:5 ro";
    } else if (!strcmp(argv[1], "full_cmdline")) {
        memset(arcs_cmdline, 'x', sizeof(arcs_cmdline) - 1);
        expected = arcs_cmdline; expected_aliases = 1;
        table[1] = (char *)(uintptr_t)0x5555;
    } else if (!strcmp(argv[1], "bounded_no_nul")) {
        if (page < (long)sizeof(arcs_cmdline)) return 81;
        guard = mmap(NULL, (size_t)page * 2, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (guard == MAP_FAILED || mprotect((char *)guard + page, (size_t)page, PROT_NONE))
            return 82;
        arg1 = (char *)guard + page - (sizeof(arcs_cmdline) - 1);
        memset((char *)arg1, 'q', sizeof(arcs_cmdline) - 1);
        table[2] = (char *)(uintptr_t)0x5555;
        expected = "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq";
        expected_aliases = 2;
    } else if (!strcmp(argv[1], "one_byte_left")) {
        memset(arcs_cmdline, 'x', sizeof(arcs_cmdline) - 2);
        expected = "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx ";
        expected_aliases = 2;
    } else return 83;
    prom_init_cmdline();
    if (strcmp(arcs_cmdline, expected)) {
        fprintf(stderr, "Got <%s>, expected <%s>\n", arcs_cmdline, expected); return 1;
    }
    if (expected_aliases >= 0 && aliases != (unsigned int)expected_aliases) return 2;
    if (arcs_cmdline[sizeof(arcs_cmdline) - 1]) return 3;
    if (guard != MAP_FAILED) munmap(guard, (size_t)page * 2);
    return 0;
}
'''


class PromTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='hg1-prom-test-')
        directory = Path(cls.temp.name)
        source = SOURCE.read_text()
        start = source.index('static void __init prom_init_cmdline(void)')
        end = source.index('\nvoid __init prom_init(void)', start)
        harness = directory / 'prom-test.c'
        harness.write_text(PREAMBLE + source[start:end] + HARNESS)
        cls.executable = directory / 'prom-test'
        subprocess.run(['cc', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                        str(harness), '-o', str(cls.executable)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()


def make_test(case):
    def test(self):
        result = subprocess.run([str(self.executable), case], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
    return test


for _case in ('stock_a', 'stock_b', 'ordinary_argv0', 'physical', 'kseg0', 'only_null',
              'null_table', 'unaligned_table', 'zero_argc', 'negative_argc', 'excessive_argc',
              'maximum_argc', 'empty_argument', 'embedded_null', 'preserve_existing',
              'full_cmdline', 'bounded_no_nul', 'one_byte_left'):
    setattr(PromTests, 'test_' + _case, make_test(_case))


if __name__ == '__main__':
    unittest.main(verbosity=2)
