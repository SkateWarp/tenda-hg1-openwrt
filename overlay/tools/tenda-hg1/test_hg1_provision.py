#!/usr/bin/env python3
"""Exercise the actual HG1 provisioner using synthetic files, never a device."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
INIT = ROOT / 'package/utils/gpon-provision/files/gpon_provision.init'


class ProvisionTests(unittest.TestCase):
    def stage(self, change=None):
        with tempfile.TemporaryDirectory(prefix='hg1-staging-') as name:
            d = Path(name)
            params = d / 'params'
            params.mkdir()
            for key in ('gpon_hold', 'laser_off', 'skip_bosa'):
                (params / key).write_text('Y\n')
            for key in ('sn', 'password', 'vendor_id', 'hw_ver', 'sw_ver1',
                        'sw_ver2', 'model', 'product_code', 'loid', 'loid_passwd'):
                (params / ('onu_' + key)).write_text('untouched')
            (d / 'health').write_text('driver_ready: 1\nhg1_rx_profile_staged: 1\nhg1_identity_staged: 1\n')
            (d / 'identity').write_text('sn=TEST01234567\nploam_passwd=\nvendor_id=TEST\nhw_ver=HG1-test\n'
                                       'model=HG1-test\nproduct_code=1\nloid=\nloid_passwd=\n')
            (d / 'rtk').write_text('''#!/bin/sh
case "$3" in
 hg1_optics_plan) [ ! -f "$HG1_TEST/invalid" ] || exit 1
   printf '{"plan_valid":true}\\n' ;;
 all) cat "$HG1_TEST/identity" ;;
 *) exit 2 ;;
esac
''')
            (d / 'rtk').chmod(0o700)
            source = INIT.read_text().replace('. /lib/functions/gpon-cal.sh', ':')
            source = source.replace('. /lib/functions/onu-identity.sh', ':')
            (d / 'init').write_text(source)
            if change:
                change(d, params)
            harness = r'''
. "$1/init"
RTK="$1/rtk"
HG1_STATUS="$1/status"
HG1_PLAN="$1/plan"
LASER_PARAM_DIR="$1/params"
OMCI_ID_DIR="$1/params"
GPON_HEALTH="$1/health"
log() { :; }
config_load() { :; }
config_get() {
 case "$3" in
 source) eval "$1=factory" ;;
 config_part) eval "$1=config" ;;
 esac
}
owrt_version() { printf 'OpenWrt-HG1'; }
hg1_stage_identity
'''
            result = subprocess.run(['/bin/sh', '-c', harness, 'test', name],
                                    env=dict(os.environ, HG1_TEST=name), capture_output=True)
            status = json.loads((d / 'status').read_text())
            values = {p.name: p.read_text() for p in params.iterdir() if p.is_file()}
            return result.returncode, status, values

    def test_valid_unit_stages_identity_and_never_laser_values(self):
        rc, status, values = self.stage()
        self.assertEqual(rc, 0)
        self.assertEqual(status, dict(schema=1, adapter='rtl8290b-hg1-v1', plan_valid=True,
                                     digital_profile_staged=True, stage='staged', reason='staged-guarded'))
        self.assertEqual(values['onu_sn'], 'TEST01234567')
        self.assertEqual(values['onu_password'], '\n')
        self.assertEqual(values['onu_sw_ver1'], 'OpenWrt-HG1\n')
        self.assertNotIn('laser_bias', values)
        self.assertNotIn('laser_mod', values)

    def test_each_guard_required_before_identity(self):
        for key in ('gpon_hold', 'laser_off', 'skip_bosa'):
            with self.subTest(key=key):
                rc, status, values = self.stage(lambda d, p: (p / key).write_text('N\n'))
                self.assertNotEqual(rc, 0)
                self.assertEqual(status['reason'], 'driver-not-ready')
                self.assertEqual(values['onu_sn'], 'untouched')
                self.assertEqual(values['onu_password'], 'untouched')

    def test_invalid_calibration_never_stages_identity(self):
        rc, status, values = self.stage(lambda d, p: (d / 'invalid').touch())
        self.assertNotEqual(rc, 0)
        self.assertFalse(status['plan_valid'])
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_missing_password_never_inherits_default(self):
        def change(d, p):
            f = d / 'identity'
            f.write_text(f.read_text().replace('ploam_passwd=\n', ''))
        rc, status, values = self.stage(change)
        self.assertNotEqual(rc, 0)
        self.assertEqual(status['reason'], 'factory-unavailable')
        self.assertEqual(values['onu_password'], 'untouched')
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_failed_parameter_stops_before_serial(self):
        def change(d, p):
            f = p / 'onu_vendor_id'
            f.unlink()
            f.mkdir()
        rc, status, values = self.stage(change)
        self.assertNotEqual(rc, 0)
        self.assertFalse(status['digital_profile_staged'])
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_receiver_profile_must_have_passed_readback(self):
        rc, status, values = self.stage(lambda d, p: (d / 'health').write_text('driver_ready: 1\n'))
        self.assertNotEqual(rc, 0)
        self.assertEqual(status['reason'], 'driver-not-ready')
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_staging_requires_kernel_acknowledgement(self):
        rc, status, _ = self.stage(lambda d, p: (d / 'health').write_text(
            'driver_ready: 1\nhg1_rx_profile_staged: 1\nhg1_identity_staged: 0\n'))
        self.assertNotEqual(rc, 0)
        self.assertEqual(status['reason'], 'driver-rejected')
        self.assertFalse(status['digital_profile_staged'])


if __name__ == '__main__':
    unittest.main()
