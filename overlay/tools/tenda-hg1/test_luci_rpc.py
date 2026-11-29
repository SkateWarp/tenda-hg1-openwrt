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
IPTV = ROOT / 'package/utils/tenda-hg1-port-policy/files/hg1_iptv.uc'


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
    get_all: function(c,s) { return data.sections?.[c + '.' + s]; },
    foreach: function(c,t,fn) { for (let rule in data.rules) fn(rule); }
}; }
''')
        self.uci = {'values': {}, 'rules': []}
        self.iptv = self.root / 'omcproxy'
        (self.root / 'hg1_network.uc').write_text(IPTV.with_name('hg1_network.uc').read_text())
        (self.root / 'hg1_iptv.uc').write_text(IPTV.read_text().replace('/usr/libexec/hg1-omcproxy', str(self.iptv)))
        self.defaults_reader = self.root/'identity-defaults-reader'
        self.defaults_reader.write_text('#!/bin/sh\ncat identity-defaults-output\nexit 0\n')
        self.defaults_reader.chmod(0o755)
        (self.root/'identity-defaults-output').write_text('{}')
        self.renderer = self.root/'renderer'
        self.renderer.write_text('#!/bin/sh\ncat render-output\nexit "$(cat render-code)"\n')
        self.renderer.chmod(0o755)
        (self.root/'render-output').write_text('')
        (self.root/'render-code').write_text('0')
        source = SOURCE.read_text()
        source = re.sub(r"'/(?:etc/ont|proc|tmp|var/run|sys)/",
                        lambda m: "'" + str(self.root) + m[0][1:], source)
        source = source.replace("'/bin/sync'", "'/bin/true'").replace('/usr/sbin/hg1-vlan render', str(self.renderer))
        source = source.replace('/etc/init.d/gpon_provision identity_defaults', str(self.defaults_reader))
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

    def test_writable_configuration_mount(self):
        mounts = self.root / 'proc/mounts'
        self.assertIsNone(self.call('status')['persistent'])
        flash = '/dev/mtdblock6 /overlay jffs2 rw,noatime 0 0\n'
        active = 'overlayfs:/overlay / overlay rw,lowerdir=/,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n'
        fallback = (flash +
                    'overlayfs:/overlay /rom overlay ro,lowerdir=/,upperdir=/overlay/upper 0 0\n'
                    'tmpfs /tmp/root tmpfs rw,mode=755 0 0\n'
                    'overlayfs:/tmp/root / overlay rw,lowerdir=/,upperdir=/tmp/root/upper 0 0\n')
        for table, expected in [
            (flash + active, True),
            (fallback, False),
            (active + flash.replace('rw,', 'ro,'), False),
            (flash + active.replace('/overlay/upper,', '/overlay/upper-old,'), False),
            (flash + active + 'tmpfs /etc/config/gpon tmpfs rw 0 0\n', False),
            (flash + active + 'tmpfs /tmp tmpfs rw 0 0\n', True),
            (fallback + '/dev/mtdblock6 /etc/config jffs2 rw 0 0\n', True),
        ]:
            mounts.write_text(table)
            with self.subTest(table=table):
                self.assertIs(self.call('status')['persistent'], expected)

    def test_bridge_ownership_uses_staged_topology(self):
        rows = [
            {'.type': 'interface', '.name': 'wan', 'device': 'internet', 'proto': 'pppoe'},
            {'.type': 'device', 'type': '8021q', 'name': 'internet', 'ifname': 'operator', 'vid': '20'},
            {'.type': 'device', 'type': '8021ad', 'name': 'operator', 'ifname': 'gpon0', 'vid': '400'},
            {'.type': 'interface', '.name': 'wan6', 'proto': 'dhcpv6', 'device': 'eth0.600'},
        ]
        ownership = self.call('vlan_ownership', {'sections': rows})
        self.assertEqual(set(ownership['outer']), {'400', '600'})
        self.assertEqual(ownership['wan_service_vlans'], {'voice': None, 'iptv': None})
        rows[-2].update(type='8021q', vid='700')
        rows[0]['device'] = 'operator'
        self.assertEqual(self.call('vlan_ownership', {'sections': rows})['wan_service_vlans'],
                         {'voice': 700, 'iptv': 700})

    def test_service_owners_match_custom_interfaces_and_native_bridge_ports(self):
        rows = [
            {'.type': 'interface', '.name': 'office', 'device': 'office-br', 'proto': 'static'},
            {'.type': 'device', 'name': 'office-br', 'type': 'bridge', 'ports': ['gpon0.400', 'eth0.80']},
            {'.type': 'interface', '.name': 'stack', 'device': 'gpon0.300.77', 'proto': 'dhcp'},
            {'.type': 'interface', '.name': 'idle', 'device': 'gpon0.200', 'proto': 'dhcp', 'disabled': '1'},
        ]
        result = self.call('vlan_ownership', {'sections': rows})
        self.assertEqual(result['service_owners'], {'voice': {'400': 'office'},
                         'iptv': {'400': 'office', '300': 'stack'}})
        self.assertEqual(set(result['outer']), {'80', '400', '300'})

    def test_identity_defaults_accept_only_bounded_nonsecret_fields(self):
        (self.root/'identity-defaults-output').write_text(json.dumps({
            'schema':1, 'available':True, 'values':{'sn':'TEST01234567',
            'sw_ver1':'OWRT-abcdef0', 'model':'x'*21, 'hw_ver':'bad\nline',
            'loid_passwd':'SECRET', 'ploam_passwd':'SECRET', 'extra':'ignored'},
            'secrets':{'loid_passwd':True,'ploam_passwd':'not-a-boolean'}}))
        info=self.call('identity_defaults')
        self.assertEqual(info['values'], {'sn':'TEST01234567','sw_ver1':'OWRT-abcdef0'})
        self.assertEqual(info['secrets'], {'loid_passwd':True,'ploam_passwd':False})
        self.assertNotIn('SECRET',json.dumps(info))

    def test_identity_defaults_refuse_broken_and_oversized_output(self):
        for body in ['{broken', 'x'*4097]:
            (self.root/'identity-defaults-output').write_text(body)
            info=self.call('identity_defaults')
            self.assertFalse(info['available'])
            self.assertEqual(info['values'],{})

    def test_missing_hardware_stays_unknown(self):
        status = self.call('status')
        self.assertIsNone(status['runtime'])
        self.assertIsNone(status['calibration'])
        self.assertFalse(status['persistent'])
        self.assertTrue(all(value is None for value in status['optical'].values()))

    def test_status_distinguishes_pending_service_vlan(self):
        pending = self.root / 'tmp/hg1-optics-reboot-required'
        self.assertFalse(self.call('status')['optical_pending'])
        pending.write_text('service-vlan\n')
        status = self.call('status')
        self.assertTrue(status['optical_pending'])
        self.assertEqual(status['optical_pending_reason'], 'service-vlan')
        pending.write_text('identity\n')
        status = self.call('status')
        self.assertTrue(status['optical_pending'])
        self.assertIsNone(status['optical_pending_reason'])

    def test_iptv_status_reflects_installation_and_saved_conflict(self):
        self.uci['values'].update({'hg1.main.mode': 'router', 'hg1.main.bridge_vlan': ['70']})
        self.uci['sections'] = {'hg1_services.iptv': {'enabled': '1', 'membership_vid': '60', 'data_vid': '70'}}
        self.assertEqual(self.call('status')['iptv'], {'installed': False, 'conflict': None})
        self.iptv.touch(mode=0o700)
        self.assertEqual(self.call('status')['iptv'], {'installed': True, 'conflict': 70})

    def test_huawei_status_accepts_only_recognized_profile_and_typed_fields(self):
        health = self.root / 'proc/gpon_health'
        health.write_text('omci_profile: huawei\nhg1_huawei_available: 1\n'
                          'hg1_huawei_qos_active: 0\nhg1_huawei_qos_error: -5\n'
                          'hg1_olt_clock: 2\nonu_sn: TEST01234567\n')
        self.assertEqual(self.call('status')['health'], {
            'omci_profile': 'huawei', 'hg1_huawei_available': 1, 'hg1_huawei_qos_active': 0,
            'hg1_huawei_qos_error': -5, 'hg1_olt_clock': 2,
        })
        health.write_text('omci_profile: custom-device-text\nhg1_olt_clock: unexpected\n')
        self.assertEqual(self.call('status')['health'], {})

    def test_reset_flag_and_recorded_o5_losses_are_bounded(self):
        health = self.root / 'proc/gpon_health'
        for pending, losses in ((0, 0), (1, 2), (0, 4294967295)):
            with self.subTest(pending=pending, losses=losses):
                health.write_text(f'nic_reset_pending: {pending}\no5_lost: {losses}\n')
                self.assertEqual(self.call('status')['health'], {'nic_reset_pending': pending, 'o5_lost': losses})
        for body in ('nic_reset_pending: 2\no5_lost: -1\n', 'nic_reset_pending: -1\no5_lost: 4294967296\n'):
            health.write_text(body)
            self.assertEqual(self.call('status')['health'], {})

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

    def service_fixture(self):
        return dict(schema=1, available=True, compiled=True, error=0, packet_engine_active=False,
            graph=dict(interworking_points=1, routes=1, unresolved=0, unsupported=0, conflicts=0, locked=0),
            routes=[dict(uni_class=329, uni=1537, gem=0, ctp=12, iw_class=266, iw=0, direction=3,
                flags=7, blocked=0, alloc=0, bridge=0, mapper=0, pbit_mask=255,
                programs=[0,None,None,None,None], filters=[None,0], password='never-expose')],
            programs=[dict(inst=0, input_tpid=0x88a8, output_tpid=0x8100, downstream_mode=2,
                rows=['f8000000e8000000000f0000000f0000'])],
            filters=[dict(inst=0, operation=16, tci=[500])], secret='never-expose')

    def test_service_graph_preserves_typed_zero_identifiers_and_uninstalled_state(self):
        data = self.service_fixture()
        (self.root/'proc/gpon_services').write_text(json.dumps(data))
        got = self.call('overview')['services']
        self.assertTrue(got['compiled'])
        self.assertFalse(got['packet_engine_active'])
        self.assertEqual(got['routes'][0]['gem'], 0)
        self.assertEqual(got['routes'][0]['alloc'], 0)
        self.assertEqual(got['routes'][0]['programs'][0], 0)
        self.assertNotIn('never-expose', json.dumps(got))

    def test_failed_service_compilation_never_exposes_partial_routes(self):
        data = self.service_fixture()
        data.update(compiled=False, error=-28, packet_engine_active=True)
        (self.root/'proc/gpon_services').write_text(json.dumps(data))
        got = self.call('overview')['services']
        self.assertEqual(got['error'], -28)
        self.assertFalse(got['packet_engine_active'])
        self.assertEqual(got['routes'], [])

    def test_legacy_vlan_programs_are_bounded_and_resolve_to_typed_stages(self):
        data = self.service_fixture()
        data['legacy'] = [dict(inst=42, tci=0xb1f4, upstream_mode=2, downstream_mode=1)]
        data['routes'][0]['legacy'] = [None,None,None,None,0]
        (self.root/'proc/gpon_services').write_text(json.dumps(data))
        got = self.call('overview')['services']
        self.assertEqual(got['legacy'], data['legacy'])
        self.assertEqual(got['routes'][0]['legacy'], data['routes'][0]['legacy'])
        for key,value in [('upstream_mode',3),('downstream_mode',2),('tci',65536),('inst',-1)]:
            changed = json.loads(json.dumps(data))
            changed['legacy'][0][key] = value
            (self.root/'proc/gpon_services').write_text(json.dumps(changed))
            self.assertIsNone(self.call('overview')['services'])
        data['routes'][0]['legacy'] = [0,None,None,None,None]
        (self.root/'proc/gpon_services').write_text(json.dumps(data))
        self.assertIsNone(self.call('overview')['services'])
        data['routes'][0]['blocked'] = 1
        (self.root/'proc/gpon_services').write_text(json.dumps(data))
        self.assertEqual(self.call('overview')['services']['routes'][0]['blocked'], 1)
        data['routes'][0]['legacy'][0] = 1
        (self.root/'proc/gpon_services').write_text(json.dumps(data))
        self.assertIsNone(self.call('overview')['services'])

    def test_service_installation_preserves_direction_and_rejects_invalid_masks(self):
        for direction,installed in [(3,1),(3,2),(3,3),(1,1),(2,2)]:
            data=self.service_fixture()
            data['packet_engine_active']=True
            data['routes'][0].update(direction=direction,installed=installed)
            (self.root/'proc/gpon_services').write_text(json.dumps(data))
            got=self.call('overview')['services']
            self.assertEqual(got['routes'][0]['installed'],installed)
            self.assertTrue(got['packet_engine_active'])
        for direction,installed in [(1,2),(2,3),(3,4),(3,-1),(3,'1')]:
            data=self.service_fixture()
            data['routes'][0].update(direction=direction,installed=installed)
            (self.root/'proc/gpon_services').write_text(json.dumps(data))
            self.assertIsNone(self.call('overview')['services'])

    def test_invalid_service_snapshot_is_not_used_as_traffic_evidence(self):
        for bad in ('gem', 'programs', 'flags', 'row', 'count', 'schema', 'oversized'):
            data = self.service_fixture()
            if bad == 'gem': data['routes'][0]['gem'] = 4096
            if bad == 'programs': data['routes'][0]['programs'][0] = 1
            if bad == 'flags': data['routes'][0]['flags'] = '7'
            if bad == 'row': data['programs'][0]['rows'][0] = '<script>'
            if bad == 'count': data['graph']['routes'] = 2
            if bad == 'schema': data['schema'] = 2
            if bad == 'oversized': data['padding'] = 'x'*65536
            with self.subTest(bad=bad):
                (self.root/'proc/gpon_services').write_text(json.dumps(data))
                self.assertIsNone(self.call('overview')['services'])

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
