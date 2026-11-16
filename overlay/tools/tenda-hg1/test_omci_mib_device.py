#!/usr/bin/env python3
"""Run actual MIB handlers and the CLI with synthetic models, never hardware."""
from pathlib import Path
import os
import resource
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import test_omci_services as service_tests


class MibDeviceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='hg1-mib-device-')
        cls.binary = Path(cls.temp.name) / 'mib-device'
        try:
            with patch.dict(os.environ, {'HG1_MIB_DEVICE_BINARY': str(cls.binary)}):
                service_tests.OmciServiceTests().run_service('mib_device_test.c')
        except Exception:
            cls.temp.cleanup()
            raise

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def run_cli(self, *args, fault=None, expected=0):
        env = dict(os.environ)
        env.pop('HG1_MIB_FAULT', None)
        if fault:
            env['HG1_MIB_FAULT'] = fault
        result = subprocess.run([str(self.binary), *args], capture_output=True, text=True,
                                timeout=15, env=env,
                                preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_CORE, (0, 0)))
        self.assertEqual(result.returncode, expected, result.stderr[-2000:])
        self.assertNotIn('runtime error:', result.stderr)
        self.assertNotIn('AddressSanitizer', result.stderr)
        return result

    def test_full_inventory_and_honest_availability(self):
        r = self.run_cli('dump')
        lines = r.stdout.splitlines()
        self.assertIn('ME 2 instance 0 ', lines[0])
        self.assertIn('ME 2000 instance 9 (0x0009) source=stored+opaque', r.stdout)
        self.assertIn('body source=native length=4 value=3124ff87', r.stdout)
        self.assertIn('attribute 7 source=native table state=counted-only', r.stdout)
        self.assertIn('attribute 6 source=native table length=48 value=', r.stdout)
        footer = lines[-1]
        for value in ['enumeration=complete', 'unavailable=', 'counted_only=',
                      'wildcard_instances=not-enumerated', 'values_sampled_over_time=yes']:
            self.assertIn(value, footer)

    def test_full_table_bytes_and_decimal_hex_filter(self):
        decimal = self.run_cli('dump', '4048').stdout
        self.assertEqual(decimal, self.run_cli('dump', '0x0fd0').stdout)
        self.assertEqual(decimal, self.run_cli('dump', '0X0FD0').stdout)
        row = next(x for x in decimal.splitlines() if x.startswith('  attribute 4 '))
        expected = bytes((i ^ (i >> 8) ^ 0x51) & 255 for i in range(16384)).hex()
        self.assertEqual(row, '  attribute 4 source=profile table length=16384 value=' + expected)
        self.assertIn('instances=1 attributes=1 values=1 unavailable=0', decimal)
        self.assertNotIn('ME 256 ', decimal)

    def test_unavailable_counters_have_no_invented_value(self):
        text = self.run_cli('dump', '24').stdout
        attributes = [x for x in text.splitlines() if x.startswith('  attribute ')]
        self.assertEqual(len(attributes), 16)
        self.assertTrue(all('state=unavailable' in x and 'value=' not in x for x in attributes))
        self.assertIn('values=0 unavailable=16', text)

    def test_empty_filter_is_complete_bounded_inventory(self):
        text = self.run_cli('dump', '0xffff').stdout
        self.assertTrue(text.startswith('# enumeration=complete '))
        self.assertIn('instances=0 attributes=0 values=0', text)

    def test_invalid_class_filters(self):
        for arg in ['0', '0x0', '-1', '65536', 'xyz', '', '1tail']:
            with self.subTest(arg=arg):
                r = self.run_cli('dump', arg, expected=2)
                self.assertEqual(r.stdout, '')
                self.assertIn('Usage:', r.stderr)
        self.run_cli('dump', '24', 'extra', expected=2)

    def test_structural_change_and_owner_reuse_abort_dump(self):
        for fault in ['query-reset', 'read-reset', 'owner-replaced']:
            with self.subTest(fault=fault):
                r = self.run_cli('dump', fault=fault, expected=1)
                self.assertIn('# enumeration=incomplete ', r.stdout)
                self.assertNotIn('# enumeration=complete ', r.stdout)
                self.assertNotIn('5445535433333333', r.stdout)

    def test_corrupt_or_stalled_responses_fail_closed(self):
        for fault in ['duplicate', 'count', 'epoch', 'flags', 'stall',
                      'scalar-length', 'table-length', 'cookie', 'read-length']:
            with self.subTest(fault=fault):
                r = self.run_cli('dump', fault=fault, expected=1)
                self.assertIn('# enumeration=incomplete ', r.stdout)
                self.assertNotIn('# enumeration=complete ', r.stdout)

    def test_transport_failure_and_old_kernel(self):
        for fault in ['open', 'old-kernel']:
            with self.subTest(fault=fault):
                r = self.run_cli('dump', fault=fault, expected=1)
                self.assertIn('# enumeration=incomplete ', r.stdout)
        legacy = self.run_cli('get', '256', '0', '1', fault='old-kernel')
        self.assertIn('scalar length=4 offset=0 value=', legacy.stdout)

    def test_model_upload_truncation_is_reported(self):
        r = self.run_cli('dump', '4048', fault='dropped', expected=1)
        self.assertIn('# enumeration=truncated ', r.stdout)
        self.assertIn('upload_rows_dropped=1', r.stdout)


if __name__ == '__main__':
    unittest.main()
