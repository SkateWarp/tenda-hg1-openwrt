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

    def test_first_boot_writes_only_unsaved_settings(self):
        scripts = (
            ROOT / 'target/linux/realtek-luna/base-files/etc/uci-defaults/09-luna-lan-addr',
            ROOT / 'package/utils/tenda-hg1-port-policy/files/10-hg1-validation',
        )
        with tempfile.TemporaryDirectory() as temp:
            sandbox = Path(temp)
            defaults = sandbox / 'uci-defaults'
            defaults.mkdir()
            board = sandbox / 'board_name'
            board.write_text('tenda,hg1\n')
            commands = sandbox / 'commands'
            uci = sandbox / 'uci'
            uci.write_text('#!/bin/sh\nprintf "%s\\n" "$*" >> "$CALLS"\n'
                           '[ "$*" != "-q get network.hg1_bridge" ]\n')
            uci.chmod(0o755)
            logger = sandbox / 'logger'
            logger.write_text('#!/bin/sh\nexit 0\n')
            logger.chmod(0o755)
            env = dict(os.environ, CALLS=str(commands), PATH=f'{sandbox}:/usr/bin:/bin', PKG_UPGRADE='0')
            copies = []
            for script in scripts:
                copy = sandbox / script.name
                copy.write_text(script.read_text().replace('/tmp/sysinfo/board_name', str(board))
                                .replace('/etc/uci-defaults/', str(defaults) + '/')
                                .replace('. /lib/functions.sh', 'board_name() { echo tenda,hg1; }'))
                copies.append(copy)
            for script in copies:
                subprocess.run(['/bin/sh', str(script)], env=dict(env, PKG_UPGRADE='1'), check=True)
            self.assertFalse(commands.exists(), 'Package replacement rewrote board settings')
            domains = ('network', 'firewall', 'system')
            for preserved in ((), ('network',), ('firewall', 'system'), domains):
                with self.subTest(preserved=preserved):
                    for marker in defaults.iterdir():
                        marker.unlink()
                    for name in preserved:
                        (defaults / ('99-hg1-kept-' + name)).touch()
                    commands.write_text('')
                    for script in copies:
                        subprocess.run(['/bin/sh', str(script)], env=env, check=True)
                    calls = commands.read_text()
                    for name in domains:
                        self.assertEqual(f'-q set {name}.' in calls, name not in preserved, calls)

    def test_luci_upgrade_preserves_deleted_optical_section(self):
        self.unchanged_on_upgrade('package/utils/luci-app-hg1/root/95-hg1-luci')


if __name__ == '__main__':
    unittest.main()
