#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the real provisioning functions with regular-file fake endpoints."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
INIT = ROOT / 'package/utils/gpon-provision/files/gpon_provision.init'


class OpticsGuardTests(unittest.TestCase):
    def run_script(self, board, compatible, command):
        with tempfile.TemporaryDirectory(prefix='hg1-optics-test-') as td:
            tmp = Path(td)
            (tmp / 'board').write_text(board)
            (tmp / 'compatible').write_bytes(compatible)
            (tmp / 'serial').write_text('untouched')
            # The libraries provide unrelated platform functions; stub those
            # below. The guard and its callers remain byte-for-byte real code.
            src = INIT.read_text().replace('. /lib/functions/gpon-cal.sh', ':')
            src = src.replace('. /lib/functions/onu-identity.sh', ':')
            (tmp / 'init').write_text(src)
            harness = r'''
. "$1/init"
BOARD_NAME_PATH="$1/board"
BOARD_COMPATIBLE_PATH="$1/compatible"
GPON_SN_PATHS="$1/serial"
log() { printf 'log: %s\n' "$*"; }
provision() { printf 'provision\n'; }
restart() { printf 'restart\n'; }
procd_open_instance() { printf 'unexpected retry worker\n'; }
procd_set_param() { :; }
procd_close_instance() { :; }
config_load() { printf 'config_load\n'; }
rtk_load() { :; }
gpon_serial() { printf 'TEST01234567'; }
config_get() {
 case "$3" in
  source) eval "$1=manual" ;;
  config_part) eval "$1=config" ;;
  sn) eval "$1=TEST01234567" ;;
 esac
}
optics_backend() { printf 'self-managed\n'; }
laser_from_unit() { printf 'laser_from_unit\n'; }
set_password() { printf 'set_password\n'; }
set_omci_identity() { printf 'set_omci_identity\n'; }
hg1_stage_identity() { printf 'hg1_stage_identity\n'; }
'''
            result = subprocess.run(['/bin/sh', '-c', harness + '\n' + command,
                                     'guard-test', td], capture_output=True, text=True)
            return result, (tmp / 'serial').read_text()

    def test_hg1_board_blocks_activation_and_retries(self):
        result, serial = self.run_script('tenda,hg1\n', b'', 'start_service')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(serial, 'untouched')
        self.assertIn('optical activation blocked', result.stdout)
        self.assertIn('provision\n', result.stdout)
        self.assertNotIn('config_load', result.stdout)
        self.assertNotIn('laser_from_unit', result.stdout)
        self.assertNotIn('retry worker', result.stdout)
        self.assertIn('hg1_stage_identity\n', result.stdout)

    def test_device_tree_fallback_blocks_without_sysinfo(self):
        result, serial = self.run_script('', b'tenda,hg1\0realtek,rtl9601d\0', 'try_identity')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(serial, 'untouched')
        self.assertIn('optical activation blocked', result.stdout)

    def test_reload_finishes_without_omci_activation(self):
        result, serial = self.run_script('tenda,hg1\n', b'', 'reload_service')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, 'restart\n')
        self.assertEqual(serial, 'untouched')

    def test_other_board_still_provisions_fake_endpoint(self):
        result, serial = self.run_script('test,other\n', b'test,other\0', 'try_identity')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(serial, 'TEST01234567')
        self.assertIn('laser_from_unit', result.stdout)
        self.assertIn('GPON serial accepted', result.stdout)

    def test_prefix_does_not_match_another_board(self):
        result, serial = self.run_script('', b'tenda,hg10\0', 'try_identity')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(serial, 'TEST01234567')


if __name__ == '__main__':
    unittest.main()
