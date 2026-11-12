#!/usr/bin/env python3
"""Exercise the actual ucode backend with relocated files and a UCI adapter.

The host ucode interpreter is built from the same source as the target. The
command adapters replace the fixed sync and VLAN-render commands with local fixtures; no device is
accessed and these tests do not establish physical power-loss durability.
"""
import json
import os
import re
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
UCODE = ROOT / 'staging_dir/hostpkg/bin/ucode'
SOURCE = ROOT / 'package/utils/luci-app-hg1/root/hg1.uc'


@unittest.skipUnless(UCODE.is_file(), 'Build the LuCI host ucode dependency first')
class LuCIRpc(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='hg1-luci-rpc-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        for directory in ('etc/ont', 'proc', 'tmp/sysinfo', 'var/run', 'sys/module/rtl9602c_eth/parameters', 'sys/class/net/eth0'):
            (self.root / directory).mkdir(parents=True)
        (self.root / 'uci.uc').write_text('''import { readfile } from 'fs';
export function cursor() { let data = json(readfile('uci.json')); return {
    get: function(c,s,k) { return data.values[c + '.' + s + '.' + k]; },
    foreach: function(c,t,fn) { for (let rule in data.rules) fn(rule); }
}; }
''')
        self.uci = {'values': {}, 'rules': []}
        self.renderer = self.root/'renderer'
        self.renderer.write_text('#!/bin/sh\ncat render-output\nexit "$(cat render-code)"\n')
        self.renderer.chmod(0o755)
        (self.root/'render-output').write_text('')
        (self.root/'render-code').write_text('0')
        source = SOURCE.read_text()
        source = re.sub(r"'/(?:etc/ont|proc|tmp|var/run|sys)/",
                        lambda m: "'" + str(self.root) + m[0][1:], source)
        source = source.replace("'/bin/sync'", "'/bin/true'").replace('/usr/sbin/hg1-vlan render', str(self.renderer))
        self.plugin = self.root / 'hg1.uc'
        self.plugin.write_text(source)
        self.config = self.root / 'etc/ont/telemetry.conf'
        self.config.write_text('ENABLED=0\nTRANSPORT=http\n')

    def call(self, method, arguments=None):
        (self.root/'uci.json').write_text(json.dumps(self.uci))
        program = 'let backend = loadfile(%s)(); print(sprintf("%%J", backend.hg1.%s.call(%s)));' % (
            json.dumps(str(self.plugin)), method, json.dumps({'args': arguments or {}}))
        result = subprocess.run([str(UCODE), '-L', str(self.root / '*.uc'), '-e', program],
                                cwd=self.root, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def test_missing_hardware_stays_unknown(self):
        status = self.call('status')
        self.assertIsNone(status['runtime'])
        self.assertIsNone(status['calibration'])
        self.assertFalse(status['persistent'])
        self.assertTrue(all(value is None for value in status['optical'].values()))

    def test_expired_channels_are_not_reported_as_measurements(self):
        runtime = dict(schema=1, running=1, error=0, cold_configured=1, post_cold_configured=1,
            valid_channels=31, temperature_q8=6528, vcc_100uv=33000, bias_2ua=1500,
            tx_power_01uw=10000, rx_power_01uw=100, tx_cdbm=0, rx_cdbm=-2000,
            age_ms=[10, 20, 30, 40, 15001])
        (self.root/'proc/hg1_optics').write_text(json.dumps(runtime))
        values = self.call('status')['optical']
        self.assertEqual(values['temperature_c'], 25.5)
        self.assertEqual(values['voltage_v'], 3.3)
        self.assertEqual(values['bias_ma'], 3)
        self.assertIsNone(values['rx_dbm'])

    def test_malformed_runtime_is_unknown(self):
        (self.root/'proc/hg1_optics').write_text('{invalid')
        self.assertTrue(all(v is None for v in self.call('status')['optical'].values()))

    def test_overview_keeps_absent_hardware_and_unapplied_rules_unknown(self):
        result = self.call('overview')
        self.assertIsNone(result['ethernet']['carrier'])
        self.assertIsNone(result['ethernet']['speed'])
        self.assertIsNone(result['vlans']['provisioned'])
        self.assertFalse(result['vlans']['available'])
        self.assertTrue(result['translation']['valid'])
        self.assertFalse(result['translation']['installed'])

    def test_overview_exposes_only_whitelisted_rule_fields(self):
        self.uci['rules'] = [{'enabled': '1', 'outer_vid': '100', 'new_vid': '200',
                             'password': 'do-not-expose', 'direction': 'x'*33}]
        self.uci['values']['network.wan.password'] = 'do-not-expose'
        result = self.call('overview')
        self.assertEqual(result['translation']['rules'], [{'enabled':'1','outer_vid':'100','new_vid':'200'}])
        self.assertNotIn('do-not-expose', json.dumps(result))

    def test_overview_compares_saved_rules_with_last_successful_application(self):
        (self.root/'render-output').write_text('validated tc batch\n')
        applied = self.root/'var/run/hg1-vlan.batch'
        applied.write_text('validated tc batch\n')
        self.assertTrue(self.call('overview')['translation']['installed'])
        applied.write_text('old tc batch\n')
        self.assertFalse(self.call('overview')['translation']['installed'])
        (self.root/'render-code').write_text('1')
        self.assertFalse(self.call('overview')['translation']['valid'])

    def test_overview_parses_census_without_inventing_service_associations(self):
        (self.root/'proc/gpon_vlan').write_text('vlan1 provisioned 20,100-102\n'
            'vlan1 rx none untagged 5\nvlan1 tx 0,4094 untagged 10\n')
        result = self.call('overview')['vlans']
        self.assertEqual(result['provisioned'], [{'first':20,'last':20},{'first':100,'last':102}])
        self.assertEqual(result['rx'], [])
        self.assertEqual(result['rx_untagged'], 5)
        self.assertEqual(result['tx'][-1]['last'], 4094)
        self.assertNotIn('gem', result)

    def test_invalid_or_truncated_census_is_not_shown_as_complete(self):
        census = self.root/'proc/gpon_vlan'
        for value in ('4095', '200-100', '3,', '0-5000'):
            with self.subTest(value=value):
                census.write_text('vlan1 provisioned '+value+'\n')
                self.assertIsNone(self.call('overview')['vlans']['provisioned'])
        census.write_text('vlan1 provisioned 20,100-')
        self.assertIsNone(self.call('overview')['vlans']['provisioned'])
        census.write_text('vlan1 provisioned '+('1,'*3000))
        self.assertFalse(self.call('overview')['vlans']['available'])

    def test_ethernet_carrier_and_speed_are_independent_of_wan_session(self):
        (self.root/'sys/class/net/eth0/carrier').write_text('1\n')
        (self.root/'sys/class/net/eth0/speed').write_text('1000\n')
        self.assertEqual(self.call('overview')['ethernet'], {'carrier':True,'speed':1000})
        (self.root/'sys/class/net/eth0/speed').write_text('-1\n')
        self.assertIsNone(self.call('overview')['ethernet']['speed'])

    def test_telemetry_uses_fixed_file_and_ignores_unknown_keys_on_read(self):
        self.config.write_text('# comment\nENABLED=0\nTRANSPORT=http\nUNRELATED=ignore\n')
        self.assertEqual(self.call('telemetry_get'), {'values': {'ENABLED': '0', 'TRANSPORT': 'http'}})

    def test_valid_settings_are_saved_atomically_with_private_permissions(self):
        text = 'ENABLED=0\nTRANSPORT=mqtt\nMQTT_PASS=s\'ecret;$(touch BAD)\nMQTT_HOST=collector.example\n'
        self.assertTrue(self.call('telemetry_set', {'text': text})['ok'])
        self.assertEqual(self.config.read_text(), text)
        self.assertEqual(self.config.stat().st_mode & 0o777, 0o600)
        self.assertFalse((self.root/'BAD').exists())
        self.assertFalse(self.config.with_name('telemetry.conf.luci').exists())

    def test_invalid_requests_leave_previous_file_unchanged(self):
        original = self.config.read_bytes()
        for tail in ('PORT=0\n', 'PORT=65536\n', 'UNKNOWN=1\n', 'ENABLED=1\n',
                     'MQTT_PASS=first\nUNKNOWN=second\n', 'STREAM_MAP=00000\n',
                     'HOST=999.1.2.3\n', 'TOPIC_SINGLE=bad/+/topic\n',
                     'TOPIC_SINGLE={unexpected}\n', 'RUTA=missing-slash\n', 'POLL=-1\n'):
            with self.subTest(field=tail.split('=', 1)[0]):
                response = self.call('telemetry_set', {'text': original.decode() + tail})
                self.assertFalse(response['ok'])
                self.assertEqual(self.config.read_bytes(), original)

    def test_oversized_request_cannot_replace_configuration(self):
        original = self.config.read_bytes()
        self.assertFalse(self.call('telemetry_set', {'text': 'X' * 4097})['ok'])
        self.assertEqual(self.config.read_bytes(), original)


if __name__ == '__main__':
    unittest.main()
