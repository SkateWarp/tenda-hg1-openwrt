#!/usr/bin/env python3
"""Exercise updated platform dispatch with fake commands, never flash or hardware."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from inspect_rootfs import FORBIDDEN_SERVICES, REMOVED

ROOT = Path(__file__).resolve().parents[2]
PLATFORM = ROOT / 'target/linux/realtek-luna/base-files/lib/upgrade/platform.sh'
POLICY = ROOT / 'package/utils/tenda-hg1-port-policy/Makefile'


class UpgradeTests(unittest.TestCase):
    def dispatch(self, board, function):
        # No external command can run, even if the guard accidentally regresses.
        script = PLATFORM.read_text() + r'''
board_name() { printf '%s' "$TEST_BOARD"; }
onu_ubi_vol() { printf 'unexpected-probe\n' >&2; printf '/dev/fake'; }
onu_ubi_check_image() { printf 'fake-check\n'; return 0; }
onu_ubi_upgrade() { printf 'fake-upgrade\n'; return 0; }
mtd() { printf 'UNEXPECTED-WRITE\n'; return 99; }
fw_setenv() { printf 'UNEXPECTED-ENV\n'; return 99; }
"$TEST_FUNCTION" /nonexistent-image
'''
        return subprocess.run(['/bin/sh', '-c', script], capture_output=True, text=True,
                              env={'PATH': '/nonexistent', 'TEST_BOARD': board,
                                   'TEST_FUNCTION': function}, timeout=5)

    def test_hg1_check_never_probes_or_writes(self):
        r = self.dispatch('tenda,hg1', 'platform_check_image')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('hg1_upgrade_check', r.stderr)
        self.assertNotIn('UNEXPECTED', r.stdout+r.stderr)

    def test_hg1_forced_upgrade_never_probes_or_writes(self):
        r = self.dispatch('tenda,hg1', 'platform_do_upgrade')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('hg1_upgrade_write', r.stderr)
        self.assertNotIn('UNEXPECTED', r.stdout+r.stderr)

    def test_other_board_dispatch_is_retained(self):
        for func, expected in [('platform_check_image', 'fake-check\n'),
                               ('platform_do_upgrade', 'fake-upgrade\n')]:
            with self.subTest(function=func):
                r = self.dispatch('test,other', func)
                self.assertEqual(r.returncode, 0)
                self.assertEqual(r.stdout, expected)

    def test_policy_removes_services_only_inside_staging_root(self):
        source = POLICY.read_text().split('define Package/tenda-hg1-port-policy/postinst\n', 1)[1]
        source = source.split('\nendef', 1)[0].replace('$$', '$')
        with tempfile.TemporaryDirectory(prefix='hg1-policy-') as name:
            root = Path(name)
            for f in REMOVED:
                p = root / f
                p.parent.mkdir(parents=True, exist_ok=True)
                p.touch()
            (root / 'etc/rc.d').mkdir()
            for service in FORBIDDEN_SERVICES:
                (root / 'etc/rc.d' / ('S50' + service)).symlink_to('../init.d/' + service)
            keep = root / 'etc/init.d/ont-mongoose'
            keep.touch()
            r = subprocess.run(['/bin/sh', '-c', source],
                               env=dict(os.environ, IPKG_INSTROOT=name), capture_output=True, timeout=5)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertTrue(keep.is_file())
            self.assertFalse(any((root / f).exists() for f in REMOVED))
            self.assertEqual(list((root / 'etc/rc.d').iterdir()), [])
        for root, expected in [('/', 1), ('', 0)]:
            r = subprocess.run(['/bin/sh', '-c', source],
                               env={'PATH': '/nonexistent', 'IPKG_INSTROOT': root},
                               capture_output=True, timeout=5)
            self.assertEqual(r.returncode, expected)
            self.assertEqual(r.stderr, b'')


if __name__ == '__main__':
    unittest.main()
