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
    def run_script(self, board, compatible, command, *, real_startup=False):
        with tempfile.TemporaryDirectory(prefix='hg1-optics-test-') as td:
            tmp = Path(td)
            (tmp / 'board').write_text(board)
            (tmp / 'compatible').write_bytes(compatible)
            (tmp / 'serial').write_text('untouched')
            # The libraries provide unrelated platform functions; stub those
            # below. The guard and its callers remain byte-for-byte real code.
            src = INIT.read_text()
            for name in ('gpon-cal.sh', 'onu-identity.sh', 'onu-software-version.sh'):
                src = src.replace('. /lib/functions/' + name, ':')
            (tmp / 'init').write_text(src)
            harness = r'''
. "$1/init"
BOARD_NAME_PATH="$1/board"
BOARD_COMPATIBLE_PATH="$1/compatible"
GPON_SN_PATHS="$1/serial"
CAPACITY_PARAM="$1/capacity"
HG1_RUNTIME="$1/runtime"
HG1_CONFIG_HASH="$1/fingerprint"
HG1_REBOOT="$1/reboot"
OPTICAL_SETTING=
log() { printf 'log: %s\n' "$*"; }
provision() { printf 'provision\n'; }
restart() { printf 'restart\n'; }
procd_open_instance() { printf 'unexpected retry worker\n'; }
procd_set_param() { :; }
procd_close_instance() { :; }
config_load() { printf 'config_load\n'; }
rtk_load() { :; }
gpon_serial() { printf 'TEST01234567'; }
unit_identity() { printf 'TEST01234567'; }
config_get() {
 case "$3" in
  source) eval "$1=manual" ;;
  config_part) eval "$1=config" ;;
  sn) eval "$1=TEST01234567" ;;
  enabled) eval "$1='${OPTICAL_SETTING:-$4}'" ;;
  *) eval "$1='$4'" ;;
 esac
}
optics_backend() { printf 'self-managed\n'; }
laser_from_unit() { printf 'laser_from_unit\n'; }
optical_from_unit() { :; }
set_password() { printf 'set_password\n'; }
set_omci_identity() { printf 'set_omci_identity\n'; }
hg1_stage_identity() { printf 'stage identity\n'; return 1; }
hg1_config_fingerprint() { printf 'saved-config\n'; }
hg1_recovery_policy() { printf 'recovery %s\n' "$1"; }
hg1_optical_command() { printf 'optical %s\n' "$1"; }
'''
            if not real_startup:
                harness += "hg1_start_optics() { printf 'hg1_stage_identity\\n'; }\n"
            result = subprocess.run(['/bin/sh', '-c', harness + '\n' + command,
                                     'guard-test', td], capture_output=True, text=True)
            return result, (tmp / 'serial').read_text()

    def test_hg1_stages_identity_through_managed_optics(self):
        result, serial = self.run_script('tenda,hg1\n', b'', 'start_service')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(serial, 'untouched')
        self.assertIn('provision\n', result.stdout)
        self.assertNotIn('config_load', result.stdout)
        self.assertNotIn('laser_from_unit', result.stdout)
        self.assertNotIn('retry worker', result.stdout)
        self.assertIn('hg1_stage_identity\n', result.stdout)

    def test_device_tree_fallback_blocks_without_sysinfo(self):
        result, serial = self.run_script('', b'tenda,hg1\0realtek,rtl9601d\0', 'try_identity')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(serial, 'untouched')
        self.assertIn('hg1_stage_identity', result.stdout)

    def test_hg1_reload_stages_identity_without_restarting_the_service(self):
        result, serial = self.run_script('tenda,hg1\n', b'', 'reload_service')
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, 'hg1_stage_identity\n')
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

    def test_missing_optical_preference_leaves_transmitter_inhibited(self):
        result, _ = self.run_script('tenda,hg1\n', b'', 'hg1_start_optics', real_startup=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, 'config_load\nlog: HG1 optical startup disabled by configuration\n')

    def test_saved_enabled_preference_preserves_running_optics(self):
        command = r'''
# The separate network helper normally acknowledges the saved service VID.
hg1_sync_service_vlan() { return 0; }
OPTICAL_SETTING=1
printf '{"running":1}\n' > "$HG1_RUNTIME"
printf 'saved-config\n' > "$HG1_CONFIG_HASH"
hg1_start_optics
'''
        result, _ = self.run_script('tenda,hg1\n', b'', command, real_startup=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, 'config_load\nrecovery automatic\n')


if __name__ == '__main__':
    unittest.main()
