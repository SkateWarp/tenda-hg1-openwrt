#!/usr/bin/env python3
"""Exercise the actual HG1 provisioner using synthetic files, never a device."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from wan_device_fixture import wan_reader

ROOT = Path(__file__).resolve().parents[2]
INIT = Path(os.environ.get('HG1_PROVISION_SOURCE_TREE', str(ROOT))) / 'package/utils/gpon-provision/files/gpon_provision.init'


class ProvisionTests(unittest.TestCase):
    def stage(self, change=None, options=None, defaults=False, devices=None):
        with tempfile.TemporaryDirectory(prefix='hg1-staging-') as name:
            d = Path(name)
            params = d / 'params'
            params.mkdir()
            for key in ('gpon_hold', 'laser_off', 'skip_bosa'):
                (params / key).write_text('Y\n')
            for key in ('sn', 'password', 'vendor_id', 'hw_ver', 'sw_ver1',
                        'sw_ver2', 'model', 'product_code', 'loid', 'loid_passwd',
                        'omcc_version', 'farend', 'wan_vlan', 'fake_ok'):
                (params / ('onu_' + key)).write_text('untouched')
            (d / 'health').write_text('driver_ready: 1\nhg1_rx_profile_staged: 1\nhg1_identity_staged: 1\n')
            (d / 'identity').write_text('sn=TEST01234567\nploam_passwd=\nvendor_id=TEST\nhw_ver=HG1-test\n'
                                       'model=HG1-test\nproduct_code=1\nloid=\nloid_passwd=\n')
            (d / 'rtk').write_text('''#!/bin/sh
[ "$1" = -p ] && [ "$2" = config ] || exit 3
case "$3" in
 hg1_optics_plan) [ ! -f "$HG1_TEST/invalid" ] || exit 1
   printf '{"plan_valid":true}\\n' ;;
 all) cat "$HG1_TEST/identity" ;;
 *) exit 2 ;;
esac
''')
            (d / 'rtk').chmod(0o700)
            (d / 'options').mkdir()
            (d / 'openwrt-version').write_text('r999-abcdef0123\n')
            (d / 'onu-identity.sh').write_text((ROOT / 'target/linux/gpon-common/base-files/lib/functions/onu-identity.sh').read_text())
            (d / 'onu-software-version.sh').write_text((ROOT / 'package/utils/gpon-provision/files/onu-software-version.sh').read_text())
            for key, value in (options or {}).items():
                (d / 'options' / key).write_text(value)
            network = dict(devices or {})
            network['network.wan.device'] = (options or {}).get('wan_device', 'gpon0')
            (d / 'network.json').write_text(json.dumps({'uci': network}))
            reader = wan_reader(d, ROOT)
            source = INIT.read_text().replace('. /lib/functions/gpon-cal.sh', ':')
            source = source.replace('/usr/libexec/hg1-wan-device.uc', str(reader))
            source = source.replace('. /lib/functions/onu-identity.sh', '. "$HG1_TEST/onu-identity.sh"')
            source = source.replace('. /lib/functions/onu-software-version.sh', '. "$HG1_TEST/onu-software-version.sh"')
            source = source.replace('. /usr/share/libubox/jshn.sh', '. '+str(ROOT/'staging_dir/target-mips_mips32_musl/usr/share/libubox/jshn.sh'))
            (d / 'init').write_text(source)
            if change:
                change(d, params)
            harness = r'''
ONU_BUILD_ID="$1/build-id"
ONU_OPENWRT_VERSION="$1/openwrt-version"
. "$1/init"
RTK="$1/rtk"
HG1_STATUS="$1/status"
HG1_PLAN="$1/plan"
LASER_PARAM_DIR="$1/params"
OMCI_ID_DIR="$1/params"
GPON_HEALTH="$1/health"
log() { :; }
config_load() { :; }
uci() {
    case "$*" in
    '-q get hg1.main.mode') [ -f "$HG1_TEST/options/mode" ] && cat "$HG1_TEST/options/mode" ;;
    *) [ -f "$HG1_TEST/options/wan_device" ] && cat "$HG1_TEST/options/wan_device" || printf gpon0 ;;
    esac
}
config_get() {
 local fixture_value
 if [ -f "$HG1_TEST/options/$3" ]; then
  fixture_value=$(cat "$HG1_TEST/options/$3")
 else
  case "$3" in source) fixture_value=factory ;; config_part) fixture_value=config ;; *) fixture_value=${4:-} ;; esac
 fi
 export "$1=$fixture_value"
}
hg1_stage_identity
'''
            if defaults:
                harness = harness.replace('hg1_stage_identity\n', 'identity_defaults\n')
            result = subprocess.run((['/usr/bin/busybox', 'ash'] if defaults else ['/bin/sh']) + ['-c', harness, 'test', name],
                                    env=dict(os.environ, HG1_TEST=name, HG1_WAN_FIXTURE=str(d/'network.json'), PATH=str(ROOT/'staging_dir/host/bin')+os.pathsep+os.environ['PATH']), capture_output=True)
            if defaults:
                self.assertEqual(result.returncode, 0, result.stderr.decode())
            status = json.loads(result.stdout) if defaults and result.returncode == 0 else json.loads((d / 'status').read_text())
            values = {p.name: p.read_text() for p in params.iterdir() if p.is_file()}
            return result.returncode, status, values

    def test_defaults_follow_saved_fallbacks_without_applying_overrides(self):
        rc, info, values = self.stage(options={'source': 'manual', 'sn': 'USER89abcdef',
            'vendor_id': 'USER', 'sw_ver1': 'CUSTOM'}, defaults=True)
        self.assertEqual(rc, 0)
        self.assertTrue(info['available'])
        self.assertEqual(info['values']['sn'], 'TEST01234567')
        self.assertEqual(info['values']['vendor_id'], 'TEST')
        self.assertEqual(info['values']['sw_ver1'], 'OWRT-abcdef0')
        self.assertEqual(info['values']['sw_ver2'], 'OWRT-abcdef0')
        self.assertTrue(all(v == 'untouched' or k in ('gpon_hold','laser_off','skip_bosa')
                            for k,v in values.items()))

    def test_defaults_do_not_export_password_values(self):
        def change(d, params):
            with (d/'identity').open('a') as stream:
                stream.write('loid_passwd=SECRET-LOID\nploam_passwd=SECRET-PLOAM\nmac=02:00:00:12:34:56\n')
        rc, info, values = self.stage(change, defaults=True)
        self.assertEqual(rc, 0)
        self.assertEqual(info['secrets'], {'loid_passwd':True,'ploam_passwd':True})
        self.assertNotIn('SECRET', json.dumps(info))
        self.assertEqual(info['values']['mac'], '02:00:00:12:34:56')
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_defaults_never_invent_a_saved_identity_after_read_failure(self):
        def change(d, params):
            (d/'rtk').write_text('#!/bin/sh\nexit 3\n')
        rc, info, values = self.stage(change, defaults=True)
        self.assertEqual(rc, 0)
        self.assertFalse(info['available'])
        self.assertNotIn('sn', info['values'])
        self.assertEqual(info['values']['sw_ver1'], 'OWRT-abcdef0')
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_valid_unit_stages_identity_and_never_laser_values(self):
        rc, status, values = self.stage()
        self.assertEqual(rc, 0)
        self.assertEqual(status, dict(schema=1, adapter='rtl8290b-hg1-v1', plan_valid=True,
                                     digital_profile_staged=True, stage='staged', reason='staged-guarded'))
        self.assertEqual(values['onu_sn'], 'TEST01234567')
        self.assertEqual(values['onu_password'], '\n')
        self.assertEqual(values['onu_sw_ver1'], 'OWRT-abcdef0\n')
        self.assertEqual(values['onu_sw_ver2'], 'OWRT-abcdef0\n')
        self.assertEqual(values['onu_fake_ok'], '0\n')
        self.assertNotIn('laser_bias', values)
        self.assertNotIn('laser_mod', values)

    def test_partial_manual_identity_keeps_saved_fields_and_uses_build_version(self):
        rc, _, values = self.stage(options={'source': 'manual', 'sn': 'USER89abcdef',
                                          'sw_ver1': '', 'sw_ver2': ''})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_sn'], 'USER89abcdef')
        self.assertEqual(values['onu_vendor_id'], 'TEST\n')
        self.assertEqual(values['onu_hw_ver'], 'HG1-test\n')
        self.assertEqual(values['onu_sw_ver1'], 'OWRT-abcdef0\n')
        self.assertEqual(values['onu_sw_ver2'], 'OWRT-abcdef0\n')

    def test_legacy_build_id_remains_preferred(self):
        rc, _, values = self.stage(lambda d, p: (d / 'build-id').write_text('123456789abcdef-dirty\n'))
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_sw_ver1'], 'OWRT-1234567+\n')

    def test_invalid_legacy_id_falls_back_to_openwrt_revision(self):
        rc, _, values = self.stage(lambda d, p: (d / 'build-id').write_text('invalid-build\n'))
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_sw_ver1'], 'OWRT-abcdef0\n')

    def test_stable_snapshot_and_dirty_metadata_without_trailing_newline(self):
        for revision, expected in [('r0-17e9e83', 'OWRT-17e9e83'),
                                   ('r28600-0123456789', 'OWRT-0123456'),
                                   ('r0-17e9e83-dirty', 'OWRT-17e9e83+')]:
            with self.subTest(revision=revision):
                rc, _, values = self.stage(lambda d, p: (d / 'openwrt-version').write_text(revision))
                self.assertEqual(rc, 0)
                self.assertEqual(values['onu_sw_ver1'], expected + '\n')

    def test_missing_automatic_version_refuses_identity_before_any_parameter_write(self):
        rc, status, values = self.stage(lambda d, p: (d / 'openwrt-version').unlink())
        self.assertNotEqual(rc, 0)
        self.assertEqual(status['reason'], 'invalid-identity')
        self.assertTrue(all(v == 'untouched' for k, v in values.items() if k.startswith('onu_')))

    def test_explicit_software_versions_do_not_require_automatic_metadata(self):
        rc, _, values = self.stage(lambda d, p: (d / 'openwrt-version').unlink(),
                                  {'source': 'manual', 'sw_ver1': 'Image0', 'sw_ver2': 'Image1'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_sw_ver1'], 'Image0\n')
        self.assertEqual(values['onu_sw_ver2'], 'Image1\n')

    def test_malformed_metadata_is_not_sourced_or_announced(self):
        for revision in ['SNAPSHOT', 'r-abcdef0', 'r1-abcd', 'r1-abcdefg',
                         'r1-abcdef0 extra', 'r1-abcdef0;touch marker', 'r1-abcdef0-unknown',
                         'r1-' + 'a' * 65]:
            with self.subTest(revision=revision):
                rc, status, values = self.stage(lambda d, p: (d / 'openwrt-version').write_text(revision))
                self.assertNotEqual(rc, 0)
                self.assertEqual(status['reason'], 'invalid-identity')
                self.assertTrue(all(v == 'untouched' for k, v in values.items() if k.startswith('onu_')))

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

    def test_manual_identity_and_password_reach_driver_without_laser_override(self):
        rc, status, values = self.stage(options={'source': 'manual', 'sn': 'USER89abcdef',
            'ploam_passwd': '1234567890abcdef0123', 'vendor_id': 'USER', 'loid': 'test-loid',
            'loid_passwd': 'test-pass', 'model': 'HG1-manual',
            'hw_ver': 'LabRev1', 'sw_ver1': 'LabImage0', 'sw_ver2': 'LabImage1'})
        self.assertEqual(rc, 0)
        self.assertTrue(status['digital_profile_staged'])
        self.assertEqual(values['onu_sn'], 'USER89abcdef')
        self.assertEqual(values['onu_password'], '1234567890abcdef0123\n')
        self.assertEqual(values['onu_vendor_id'], 'USER\n')
        self.assertEqual(values['onu_loid'], 'test-loid\n')
        self.assertEqual(values['onu_loid_passwd'], 'test-pass\n')
        self.assertEqual(values['onu_hw_ver'], 'LabRev1\n')
        self.assertEqual(values['onu_sw_ver1'], 'LabImage0\n')
        self.assertEqual(values['onu_sw_ver2'], 'LabImage1\n')
        self.assertNotIn('laser_bias', values)

    def test_fake_ok_is_independent_of_manual_identity(self):
        rc, status, values = self.stage(options={'fake_ok': '1'})
        self.assertEqual(rc, 0)
        self.assertTrue(status['digital_profile_staged'])
        self.assertEqual(values['onu_fake_ok'], '1\n')
        self.assertEqual(values['onu_sn'], 'TEST01234567')

    def test_fake_ok_requires_a_compatible_kernel_only_when_enabled(self):
        def old_kernel(d, p):
            (p / 'onu_fake_ok').unlink()
        rc, status, values = self.stage(old_kernel)
        self.assertEqual(rc, 0)
        self.assertTrue(status['digital_profile_staged'])
        rc, status, values = self.stage(old_kernel, options={'fake_ok': '1'})
        self.assertNotEqual(rc, 0)
        self.assertEqual(status['reason'], 'compatibility-unavailable')
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_invalid_fake_ok_setting_is_rejected_before_driver_writes(self):
        rc, status, values = self.stage(options={'fake_ok': '2'})
        self.assertNotEqual(rc, 0)
        self.assertEqual(status['reason'], 'invalid-identity')
        self.assertEqual(values['onu_fake_ok'], 'untouched')
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_factory_source_ignores_saved_manual_identity(self):
        rc, _, values = self.stage(options={'source': 'factory', 'sn': 'USER89abcdef',
            'ploam_passwd': 'different', 'vendor_id': 'USER'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_sn'], 'TEST01234567')
        self.assertEqual(values['onu_password'], '\n')
        self.assertEqual(values['onu_vendor_id'], 'TEST\n')

    def test_invalid_manual_identity_is_rejected_before_any_driver_write(self):
        for key, value in [('sn', 'bad'), ('ploam_passwd', 'too-long-password'),
                           ('loid', 'line\nbreak'), ('model', 'M' * 21),
                           ('product_code', '65536'), ('vendor_id', 'LONGER')]:
            with self.subTest(field=key):
                rc, status, values = self.stage(options={'source': 'manual', key: value})
                self.assertNotEqual(rc, 0)
                self.assertEqual(status['reason'], 'invalid-identity')
                self.assertTrue(all(value == 'untouched' for key, value in values.items()
                                    if key.startswith('onu_')))

    def test_empty_password_does_not_reuse_a_saved_nonempty_password(self):
        def change(d, p):
            f = d / 'identity'
            f.write_text(f.read_text().replace('ploam_passwd=\n', 'ploam_passwd=old-secret\n'))
        rc, _, values = self.stage(change, {'source': 'manual', 'ploam_mode': 'empty',
                                          'ploam_passwd': 'retained'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_password'], '\n')

    def test_explicit_empty_password_does_not_require_a_saved_password(self):
        def change(d, p):
            f = d / 'identity'
            f.write_text(f.read_text().replace('ploam_passwd=\n', ''))
        rc, _, values = self.stage(change, {'source': 'manual', 'ploam_mode': 'empty'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_password'], '\n')

    def test_saved_password_mode_ignores_a_retained_manual_password(self):
        rc, _, values = self.stage(options={'source': 'manual', 'ploam_mode': 'stored',
                                           'ploam_passwd': 'retained'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_password'], '\n')

    def test_saved_identity_ignores_a_manual_empty_password_request(self):
        def change(d, p):
            f = d / 'identity'
            f.write_text(f.read_text().replace('ploam_passwd=\n', 'ploam_passwd=old-secret\n'))
        rc, _, values = self.stage(change, {'source': 'factory', 'ploam_mode': 'empty'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_password'], 'old-secret\n')

    def test_invalid_password_mode_and_blank_custom_password_are_rejected(self):
        for mode in ['invalid', 'custom']:
            with self.subTest(mode=mode):
                rc, status, values = self.stage(options={'source': 'manual', 'ploam_mode': mode})
                self.assertNotEqual(rc, 0)
                self.assertEqual(status['reason'], 'invalid-identity')
                self.assertTrue(all(value == 'untouched' for key, value in values.items()
                                    if key.startswith('onu_')))

    def test_user_storage_setting_cannot_replace_the_calibration_source(self):
        rc, status, _ = self.stage(options={'config_part': '/tmp/foreign-calibration.bin'})
        self.assertEqual(rc, 0)
        self.assertTrue(status['plan_valid'])

    def test_manual_identity_still_requires_this_units_valid_calibration(self):
        rc, status, values = self.stage(lambda d, p: (d / 'invalid').touch(),
            {'source': 'manual', 'sn': 'USER89abcdef'})
        self.assertNotEqual(rc, 0)
        self.assertFalse(status['plan_valid'])
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_olt_mode_omcc_and_wan_vlan_reach_the_staged_model(self):
        rc, _, values = self.stage(options={'source': 'manual', 'farend': 'zte',
                                            'omcc_version': '162', 'wan_device': 'gpon0.0020'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_farend'], 'zte\n')
        self.assertEqual(values['onu_omcc_version'], '162\n')
        self.assertEqual(values['onu_wan_vlan'], '20\n')

    @staticmethod
    def huawei_driver(directory, params):
        health = directory / 'health'
        health.write_text(health.read_text() + 'hg1_huawei_available: 1\n')
        (params / 'hg1_olt_clock').write_text('untouched')

    def test_huawei_selection_keeps_saved_identity_and_enables_clock_only_on_request(self):
        for clock in (None, '1'):
            with self.subTest(clock=clock):
                opts = {'farend': 'huawei', 'vendor_id': 'USER', 'sn': 'USER89ABCDEF'}
                if clock is not None:
                    opts['olt_clock'] = clock
                rc, status, values = self.stage(self.huawei_driver, opts)
                self.assertEqual(rc, 0)
                self.assertTrue(status['digital_profile_staged'])
                self.assertEqual(values['onu_farend'], 'huawei\n')
                self.assertEqual(values['onu_sn'], 'TEST01234567')
                self.assertEqual(values['onu_vendor_id'], 'TEST\n')
                self.assertEqual(values['hg1_olt_clock'], (clock or '0') + '\n')

    def test_invalid_clock_request_does_not_reach_any_driver_parameter(self):
        rc, status, values = self.stage(self.huawei_driver, {'farend': 'huawei', 'olt_clock': 'bogus'})
        self.assertNotEqual(rc, 0)
        self.assertEqual(status['reason'], 'invalid-clock')
        self.assertEqual(values['onu_sn'], 'untouched')
        self.assertEqual(values['onu_password'], 'untouched')
        self.assertEqual(values['hg1_olt_clock'], 'untouched')

    def test_huawei_selection_requires_the_compatible_driver(self):
        rc, status, values = self.stage(options={'farend': 'huawei'})
        self.assertNotEqual(rc, 0)
        self.assertEqual(status['reason'], 'compatibility-unavailable')
        self.assertEqual(values['onu_farend'], 'untouched')
        self.assertEqual(values['onu_sn'], 'untouched')
        self.assertEqual(values['onu_password'], 'untouched')

    def test_selecting_generic_clears_the_running_clock_policy_on_next_start(self):
        rc, _, values = self.stage(self.huawei_driver, {'farend': 'generic', 'olt_clock': '1'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_farend'], 'generic\n')
        self.assertEqual(values['hg1_olt_clock'], '0\n')

    def test_explicit_provider_service_vlan_is_independent_of_local_translation(self):
        rc, _, values = self.stage(options={'source': 'factory', 'service_vlan': '0100', 'wan_device': 'gpon0.20'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_wan_vlan'], '100\n')
        rc, status, values = self.stage(options={'service_vlan': '4095'})
        self.assertNotEqual(rc, 0)
        self.assertEqual(status['reason'], 'invalid-identity')
        self.assertEqual(values['onu_sn'], 'untouched')

    def test_staged_automatic_vid_uses_outer_tag_and_honours_explicit_zero(self):
        devices = {'network.inner': 'device', 'network.inner.type': '8021q',
                   'network.inner.name': 'internet', 'network.inner.ifname': 'operator',
                   'network.inner.vid': '20', 'network.outer': 'device',
                   'network.outer.type': '8021ad', 'network.outer.name': 'operator',
                   'network.outer.ifname': 'gpon0', 'network.outer.vid': '400'}
        for override, expected in ((None, '400'), ('0', '0')):
            with self.subTest(override=override):
                options = {'wan_device': 'internet'}
                if override is not None:
                    options['service_vlan'] = override
                rc, _, values = self.stage(options=options, devices=devices)
                self.assertEqual(rc, 0)
                self.assertEqual(values['onu_wan_vlan'], expected + '\n')

    def test_passthrough_stages_default_gem_selection(self):
        rc, _, values = self.stage(options={'mode': 'passthrough', 'service_vlan': '100', 'wan_device': 'gpon0.20'})
        self.assertEqual(rc, 0)
        self.assertEqual(values['onu_wan_vlan'], '0\n')


if __name__ == '__main__':
    unittest.main()
