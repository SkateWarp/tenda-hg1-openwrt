#!/usr/bin/env python3
"""Exercise the actual CLI's profile transactions independently of the GPON device."""
import concurrent.futures
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
PACKAGE = ROOT / 'package/utils/omci-mib'
ABI = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'


class MibProfileTest(unittest.TestCase):
    def setUp(self):
        fixture = tempfile.TemporaryDirectory(prefix='hg1-mib-cli-')
        self.addCleanup(fixture.cleanup)
        path = Path(fixture.name)
        self.exe = path / 'omci-mib'
        self.config = path / 'omci-mib.conf'
        subprocess.run([
            'cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-I' + str(ABI),
            '-DGPON_MIB_CONFIG="%s"' % self.config,
            '-DGPON_MIB_LOCK="%s"' % (path / 'profile.lock'),
            '-DGPON_MIB_DEVICE="%s"' % (path / 'unavailable-device'),
            str(PACKAGE / 'src/omci-mib.c'), '-o', str(self.exe),
        ], check=True, timeout=30)

    def cli(self, *args, ok=True):
        response = subprocess.run([str(self.exe), *args], capture_output=True,
                                  text=True, timeout=15)
        self.assertEqual(response.returncode == 0, ok, response.stderr)
        return response.stdout

    def test_create_edit_delete_and_revert(self):
        self.assertEqual(self.cli('list'), '')
        self.cli('create', '0x84a0', '7')
        self.cli('set', '0x84a0', '7', '1', 'Ff0001')
        table = bytes(range(256)).hex() * 2
        self.cli('table', '0x84a0', '7', '16', table)
        self.cli('set', '0x84a0', '7', '1', 'AB')
        self.assertEqual(self.cli('list').splitlines(), [
            'create 33952 7', 'set 33952 7 1 ab', 'table 33952 7 16 ' + table])
        self.assertEqual(self.config.stat().st_mode & 0o777, 0o600)
        self.cli('delete', '0x84a0', '7', '16')
        self.cli('delete', '0x84a0', '7')
        self.assertEqual(self.cli('list').splitlines(), [
            'delete 33952 7', 'set 33952 7 1 ab', 'delete 33952 7 16'])
        self.cli('revert', '0x84a0', '7')
        self.cli('revert', '0x84a0', '7', '16')
        self.assertEqual(self.cli('list'), 'set 33952 7 1 ab\n')
        self.cli('reload', ok=False)

    def test_filter_presentation_survives_cli_restart(self):
        self.cli('set', '84', '1', '3', '0d')
        self.assertEqual(self.config.read_text(), 'set 84 1 3 0d\n')
        self.assertEqual(self.cli('list'), self.config.read_text())
        device = self.config.parent / 'unavailable-device'
        device.touch()
        self.cli('reload')
        self.assertEqual(device.read_bytes()[-1:], b'\x0d')

    def test_meter_type_override_is_local_and_reversible(self):
        self.cli('set', '280', '5', '8', '02')
        self.assertEqual(self.cli('list'), 'set 280 5 8 02\n')
        device = self.config.parent / 'unavailable-device'
        device.touch()
        self.cli('reload')
        self.assertEqual(device.read_bytes()[-1:], b'\x02')
        self.cli('revert', '280', '5', '8')
        self.assertEqual(self.cli('list'), '')

    def test_invalid_updates_keep_saved_bytes(self):
        self.cli('set', '256', '0', '1', '54455354')
        saved = self.config.read_bytes()
        for args in [
            ('set', '256', '0', '0', 'ab'), ('set', '256', '0', '17', 'ab'),
            ('set', '0', '0', '1', 'ab'), ('set', '256', '-1', '1', 'ab'),
            ('set', '256', '65536', '1', 'ab'), ('set', '256', '0', '1', 'gg'),
            ('set', '256', '0', '1', 'abc'), ('create', '2', '0', '1'),
        ]:
            self.cli(*args, ok=False)
            self.assertEqual(self.config.read_bytes(), saved)

        malformed = saved + saved
        self.config.write_bytes(malformed)
        self.cli('delete', '256', '0', '1', ok=False)
        self.assertEqual(self.config.read_bytes(), malformed)

    def test_capacity_and_concurrent_writers(self):
        def create(instance):
            self.cli('create', '4048', str(instance))

        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as executor:
            list(executor.map(create, range(128)))
        rows = ''.join('create 4048 %d\n' % instance for instance in range(128))
        self.assertEqual(self.cli('list'), rows)
        self.cli('create', '4048', '128', ok=False)
        self.assertEqual(self.config.read_text(), rows)
        self.cli('revert', '4048', '32')
        self.cli('table', '4048', '33', '1', 'ab' * 16384)
        limit = self.config.read_bytes()
        self.cli('table', '4048', '1', '1', '01', ok=False)
        self.assertEqual(self.config.read_bytes(), limit)


if __name__ == '__main__':
    unittest.main()
