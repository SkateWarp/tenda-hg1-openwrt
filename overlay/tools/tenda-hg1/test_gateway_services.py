#!/usr/bin/env python3
"""Check the service planner against a synthetic UCI database."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
UCODE = ROOT / 'staging_dir/hostpkg/bin/ucode'
SOURCE = ROOT / 'package/utils/tenda-hg1-gateway-services/files/hg1-services-plan.uc'
IPTV = ROOT / 'package/utils/tenda-hg1-port-policy/files/hg1_iptv.uc'
SIP = SOURCE.with_name('hg1_sip.uc')
PROXY = ROOT / 'package/utils/tenda-hg1-sip-proxy/files/hg1-sip-proxy.uc'


class GatewayServicePlan(unittest.TestCase):
    def render(self, voice=None, iptv=None, *, mode='router', network=None, firewall=None,
               installed=True, bridges=None, sip_installed=False, nat_installed=False,
               nat_loaded=True, args=None):
        with tempfile.TemporaryDirectory(prefix='hg1-services-') as temp:
            path = Path(temp)
            config = {'hg1': {'main': {'mode': mode, 'bridge_vlan': bridges}},
                      'network': network or {'wan': {'.type': 'interface', 'device': 'gpon0.20'}},
                      'firewall': firewall or {}, 'hg1_services': {'voice': voice, 'iptv': iptv}}
            proxy = path / 'omcproxy'
            if installed:
                proxy.touch(mode=0o700)
            (path / 'hg1_network.uc').write_text(IPTV.with_name('hg1_network.uc').read_text())
            (path / 'hg1_iptv.uc').write_text(IPTV.read_text().replace('/usr/libexec/hg1-omcproxy', str(proxy)))
            sip = path / 'siproxd.xz'
            sip.touch()
            sip_init = path / 'sip-proxy.init'
            if sip_installed:
                sip_init.touch(mode=0o700)
            nat_package = path / 'kmod-hg1-sip-nat.list'
            if nat_installed:
                nat_package.touch()
            if nat_loaded:
                (path / 'nf_conntrack_sip').mkdir()
                (path / 'nf_nat_sip').mkdir()
            source = SIP.read_text().replace('/usr/libexec/hg1-siproxd.xz', str(sip))
            source = source.replace('/etc/init.d/hg1-sip-proxy', str(sip_init))
            source = source.replace('/lib/apk/packages/kmod-hg1-sip-nat.list', str(nat_package))
            for module in ('nf_conntrack_sip', 'nf_nat_sip'):
                source = source.replace('/sys/module/' + module, str(path / module))
            (path / 'hg1_sip.uc').write_text(source)
            (path / 'uci.uc').write_text('let db = ' + json.dumps(config) + """; export function cursor() {
                return { get_all: (p, s) => db[p]?.[s], get: (p, s, o) => o ?
                    db[p]?.[s]?.[o] : db[p]?.[s]?.['.type'],
                    foreach: function(p,t,cb) {
                        for (let name in keys(db[p] ?? {})) {
                            let row = db[p][name];
                            if (row?.['.type'] == t) cb({...row, '.name': name});
                        }
                    } };
            }""")
            command = [str(SOURCE), mode] if args is None else [str(PROXY), *args]
            return subprocess.run([str(UCODE), '-L', temp+'/*.uc', *command],
                                  capture_output=True, text=True)

    def sip_voice(self, **overrides):
        return dict(dict(enabled='1', vid='40', proto='dhcp', sip_mode='proxy',
                         sip_client='192.0.2.52', sip_server='198.18.40.1',
                         sip_media='198.18.41.0/24'), **overrides)

    def test_sip_proxy_routes_and_filters_use_the_same_profile(self):
        voice = self.sip_voice(sip_listen_port='15050', sip_server_port='15060')
        result = self.render(voice, sip_installed=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        for line in ('network.hg1_voice_route_0.dest=198.18.40.1/32',
                     'network.hg1_voice_route_1.dest=198.18.41.0/24',
                     'firewall.hg1_sip_signal.src_ip=198.18.40.1/32',
                     'firewall.hg1_sip_signal.dest_port=15050',
                     'firewall.hg1_sip_media.src_ip=198.18.41.0/24',
                     'firewall.hg1_sip_media.dest_port=16384-16447'):
            self.assertIn('set ' + line + '\n', result.stdout)
        result = self.render(voice, sip_installed=True, args=['br-lan', 'gpon0.40'])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('hosts_allow_reg = 192.0.2.52/32\n', result.stdout)
        self.assertIn('outbound_proxy_port = 15060\n', result.stdout)

    def test_sip_proxy_withdrawal_keeps_explicit_routes_only(self):
        firewall = {name: {'.type': 'rule'} for name in ('hg1_sip_signal', 'hg1_sip_media')}
        result = self.render(self.sip_voice(), firewall=firewall)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(set(result.stdout.splitlines()), {f'delete firewall.{name}' for name in firewall})
        result = self.render(self.sip_voice(route=['198.18.42.1/32']), firewall=firewall)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('set network.hg1_voice_route_0.dest=198.18.42.1/32\n', result.stdout)
        self.assertNotIn('set firewall.hg1_sip_', result.stdout)

    def test_invalid_sip_profile_is_rejected_before_changing_routes(self):
        for bad in (dict(sip_server='198.18.40.1\nset firewall'), dict(sip_rtp_min='16385'),
                    dict(sip_rtp_max='16513'), dict(sip_listen_port='16390')):
            with self.subTest(bad=bad):
                result = self.render(self.sip_voice(**bad), sip_installed=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, '')

    def test_sip_nat_matches_one_client_and_the_translated_destination(self):
        voice = self.sip_voice(sip_mode='nat', sip_listen_port='15050', sip_server_port='5060', masq='0')
        network = {'lan': {'ipaddr': ['192.0.2.1/24', '192.0.2.2/24']}}
        result = self.render(voice, network=network, nat_installed=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        for item in ('hg1_voice.masq=1', 'hg1_sip_dnat.src_ip=192.0.2.52/32',
                     'hg1_sip_dnat.src_dip=192.0.2.1', 'hg1_sip_dnat.src_dport=15050',
                     'hg1_sip_dnat.dest_ip=198.18.40.1', 'hg1_sip_dnat.reflection=0',
                     'hg1_sip_helper.src_ip=192.0.2.52/32', 'hg1_sip_helper.dest_ip=198.18.40.1/32',
                     'hg1_sip_helper.dest_port=5060', 'hg1_sip_helper.set_helper=sip'):
            self.assertIn('set firewall.' + item + '\n', result.stdout)
        self.assertNotIn('hg1_sip_helper.dest=', result.stdout)
        self.assertNotIn('hg1_sip_signal', result.stdout)
        self.assertNotIn('auto_helper', result.stdout)

    def test_sip_nat_rules_are_withdrawn_when_the_runtime_is_unavailable(self):
        voice = self.sip_voice(sip_mode='nat', sip_nat_address='192.0.2.1')
        firewall = {name: {'.type': 'rule'} for name in ('hg1_sip_helper', 'hg1_sip_dnat')}
        for installed, loaded in ((False, True), (True, False)):
            result = self.render(voice, firewall=firewall, nat_installed=installed, nat_loaded=loaded)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(set(result.stdout.splitlines()), {f'delete firewall.{name}' for name in firewall})

    def test_separate_services_do_not_change_pppoe_routes(self):
        out = self.render(dict(enabled='1', vid='40', proto='dhcp', route=['203.0.113.8/32']),
                          dict(enabled='1', membership_vid='60', data_vid='70', proto='static',
                               address='192.0.2.2/24'))
        self.assertEqual(out.returncode, 0, out.stderr)
        for line in ('network.hg1_voice.device=gpon0.40', 'network.hg1_voice.ip4table=10400',
                     'network.hg1_voice_guard_0.action=unreachable', 'network.hg1_voice_route_0.dest=203.0.113.8/32',
                     'network.hg1_iptv_link.ports=gpon0.60', 'network.hg1_iptv_data.device=gpon0.70',
                     'firewall.hg1_iptv_data.input=DROP', 'firewall.hg1_iptv_streams.dest_ip=224.0.0.0/4'):
            self.assertIn('set ' + line, out.stdout)
        self.assertNotIn('network.wan.', out.stdout)

    def test_shared_iptv_vlan_uses_existing_control_interface(self):
        result = self.render(iptv=dict(enabled='1', membership_vid='60', proto='dhcp'))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('network.hg1_iptv_link.ports=gpon0.60', result.stdout)
        self.assertNotIn('network.hg1_iptv_data', result.stdout)

    def test_missing_runtime_retires_iptv_and_preserves_voice(self):
        voice = dict(enabled='1', vid='40', proto='dhcp', route=['203.0.113.8/32'])
        result = self.render(voice, dict(enabled='1', membership_vid='60', proto='dhcp'),
                             installed=False, network={'hg1_iptv': {'.type': 'interface'},
                                                       'wan': {'device': 'gpon0.60', 'proto': 'none'}},
                             firewall={'hg1_iptv_igmp': {'.type': 'rule'}})
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('delete network.hg1_iptv\n', result.stdout)
        self.assertIn('delete firewall.hg1_iptv_igmp\n', result.stdout)
        self.assertIn('set network.hg1_voice.device=gpon0.40\n', result.stdout)
        self.assertNotIn('set network.hg1_iptv', result.stdout)
        result = self.render(installed=False, network={'hg1_iptv': {'.type': 'interface'},
                                                       'wan': {'device': 'gpon0.60', 'proto': 'none'}})
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, 'delete network.hg1_iptv\n')

    def test_iptv_reinstall_keeps_existing_vlan_assignments(self):
        iptv = dict(enabled='1', membership_vid='60', data_vid='70', proto='dhcp')
        cases = [
            {'bridges': ['0060']},
            {'network': {'wan': {'device': 'gpon0.70', 'proto': 'pppoe'}}},
            {'voice': {'enabled': '1', 'vid': '60', 'proto': 'dhcp', 'route': ['203.0.113.8/32']}},
        ]
        for assignments in cases:
            with self.subTest(assignments=assignments):
                result = self.render(iptv=iptv, **assignments)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertNotIn('network.hg1_iptv', result.stdout)
        result = self.render(iptv=iptv, bridges=['80'])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('set network.hg1_iptv_link.ports=gpon0.60\n', result.stdout)

    def test_named_wan_conflicts_only_with_the_same_routed_service(self):
        network = {
            'tag': {'.type': 'device', 'name': 'wan-tag', 'type': '8021q',
                    'vid': '40', 'ifname': 'gpon0'},
            'wan': {'.type': 'interface', 'device': 'wan-tag', 'proto': 'pppoe'},
        }
        voice = dict(enabled='1', vid='40', proto='dhcp', route=['203.0.113.8/32'])
        iptv = dict(enabled='1', membership_vid='60', data_vid='40', proto='dhcp')
        result = self.render(voice=voice, network=network)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('distinct interfaces', result.stderr)
        self.assertEqual(result.stdout, '')
        deferred = self.render(iptv=iptv, network=network)
        self.assertEqual(deferred.returncode, 0, deferred.stderr)
        self.assertNotIn('set network.hg1_iptv', deferred.stdout)
        # Equal numeric VIDs on another port or a different TPID can coexist.
        for link, proto, wan in (('eth0', '8021q', 'wan-tag'),
                                 ('gpon0', '8021ad', 'wan-tag')):
            with self.subTest(link=link, proto=proto, wan=wan):
                network['tag'].update(ifname=link, type=proto)
                network['wan']['device'] = wan
                for profile, values in (('voice', voice), ('iptv', iptv)):
                    result = self.render(network=network, **{profile: values})
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertIn('set network.hg1_' + profile, result.stdout)

        # The named parent can receive unstacked voice. IPTV's data device
        # installs drop filters that would also affect the WAN's inner traffic.
        network['tag'].update(ifname='gpon0', type='8021q')
        network['wan']['device'] = 'wan-tag.20'
        result = self.render(voice=voice, network=network)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('set network.hg1_voice.device=wan-tag\n', result.stdout)
        result = self.render(iptv=iptv, network=network)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn('set network.hg1_iptv', result.stdout)
        network['hg1_iptv'] = {'.type': 'interface'}
        result = self.render(iptv=iptv, network=network)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('distinct interfaces', result.stderr)
        self.assertEqual(result.stdout, '')

    def test_custom_interface_and_bridge_own_their_optical_vlan(self):
        voice = dict(enabled='1', vid='400', proto='dhcp', route=['198.18.0.0/24'])
        iptv = dict(enabled='1', membership_vid='300', data_vid='400', proto='dhcp')
        access = {'.type': 'device', 'name': 'access', 'type': '8021q',
                  'ifname': 'gpon0', 'vid': '400'}
        for section, extra in [
            ({'device': 'access', 'proto': 'dhcp'}, {}),
            ({'device': 'customer-br', 'proto': 'none'},
             {'customer': {'.type': 'device', 'name': 'customer-br',
                           'type': 'bridge', 'ports': ['eth0.80', 'access']}}),
        ]:
            network = {'wan': {'.type': 'interface', 'device': 'gpon0.100', 'proto': 'pppoe'},
                       'access': access, 'work': {'.type': 'interface', **section}, **extra}
            with self.subTest(section=section):
                result = self.render(voice=voice, network=network)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, '')
                result = self.render(iptv=iptv, network=network)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertNotIn('set network.hg1_iptv', result.stdout)
                active = dict(network, hg1_iptv={'.type': 'interface'})
                result = self.render(iptv=iptv, network=active)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, '')

        network = {'access': access, 'work': {'.type': 'interface',
                   'device': 'access.77', 'proto': 'static'}}
        result = self.render(voice=voice, network=network)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('set network.hg1_voice.device=access\n', result.stdout)
        result = self.render(iptv=iptv, network=network)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn('set network.hg1_iptv', result.stdout)

    def test_independent_service_vlans_and_existing_managed_sections(self):
        iptv = dict(enabled='1', membership_vid='300', data_vid='400', proto='dhcp')
        voice = dict(enabled='1', vid='200', proto='dhcp', route=['198.18.0.0/24'])
        network = {
            'wan': {'.type': 'interface', 'device': 'gpon0.100', 'proto': 'pppoe'},
            'unused': {'.type': 'interface', 'disabled': '1', 'device': 'gpon0.400', 'proto': 'dhcp'},
            'lan_service': {'.type': 'interface', 'device': 'eth0.300', 'proto': 'dhcp'},
            'stag': {'.type': 'device', 'type': '8021ad', 'name': 'outer', 'ifname': 'gpon0', 'vid': '200'},
            'business': {'.type': 'interface', 'device': 'outer.55', 'proto': 'static'},
            'hg1_voice': {'.type': 'interface', 'device': 'gpon0.200', 'proto': 'dhcp'},
            'hg1_iptv_data': {'.type': 'interface', 'device': 'gpon0.400', 'proto': 'none'},
        }
        result = self.render(voice=voice, iptv=iptv, network=network)
        self.assertEqual(result.returncode, 0, result.stderr)
        for expected in ['network.hg1_voice.device=gpon0.200', 'network.hg1_iptv_link.ports=gpon0.300',
                         'network.hg1_iptv_data.device=gpon0.400']:
            self.assertIn('set ' + expected + '\n', result.stdout)

    def test_non_router_retires_only_its_managed_sections(self):
        for mode in ('passthrough', 'half_bridge'):
            result = self.render(mode=mode,
              network={'hg1_iptv': {'.type': 'interface'}, 'wan': {'.type': 'interface'},
                       'hg1_voice_guard_0': {'.type': 'rule'}},
              firewall={'hg1_iptv_dhcp': {'.type': 'rule'}, 'custom': {'.type': 'rule'}})
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(set(result.stdout.splitlines()), {'delete network.hg1_iptv',
                'delete firewall.hg1_iptv_dhcp', 'delete network.hg1_voice_guard_0'})

    def test_invalid_profiles_emit_no_uci_changes(self):
        good = dict(enabled='1', vid='40', proto='dhcp', route=['203.0.113.0/24'])
        for mutation in (dict(vid='20'), dict(vid='4095'), dict(route=['0.0.0.0/0']),
                         dict(route=['203.0.113.256/32']), dict(vid='1\nset firewall')):
            with self.subTest(mutation=mutation):
                result = self.render(dict(good, **mutation))
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, '')


if __name__ == '__main__':
    unittest.main()
