#!/usr/bin/env python3
"""A package upgrade must not recreate or reset deliberately removed settings."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class PackageDefaults(unittest.TestCase):
    def unchanged_on_upgrade(self, script):
        with tempfile.TemporaryDirectory(prefix='hg1-upgrade-defaults-') as temporary:
            root = Path(temporary)
            marker = root/'unexpected-uci-access'
            uci = root/'uci'
            # No configuration sections exist in this fixture. Any attempt to
            # read or write UCI is unexpected during a package replacement.
            uci.write_text('#!/bin/sh\nprintf "unexpected\\n" >> "$HG1_UCI_MARKER"\nexit 1\n')
            uci.chmod(0o755)
            result = subprocess.run(['/bin/sh', str(ROOT/script)], capture_output=True,
                                    env=dict(os.environ, PKG_UPGRADE='1', PATH=str(root),
                                             HG1_UCI_MARKER=str(marker)))
            self.assertEqual(result.returncode, 0, result.stderr.decode())
            self.assertFalse(marker.exists(), 'An upgrade touched the user configuration')

    def test_network_upgrade_preserves_removed_or_renamed_bridge(self):
        self.unchanged_on_upgrade('package/utils/tenda-hg1-port-policy/files/10-hg1-validation')

    def test_luci_upgrade_preserves_deleted_optical_section(self):
        self.unchanged_on_upgrade('package/utils/luci-app-hg1/root/95-hg1-luci')


if __name__ == '__main__':
    unittest.main()
