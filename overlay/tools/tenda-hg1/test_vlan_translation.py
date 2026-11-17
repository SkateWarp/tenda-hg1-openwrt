#!/usr/bin/env python3
"""Validate the installed UCI-to-tc compiler; packet tests live in QEMU."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
UCODE=ROOT/'staging_dir/hostpkg/bin/ucode'
SOURCE=ROOT/'package/utils/tenda-hg1-port-policy/files/hg1-vlan-render.uc'
IPTV=SOURCE.with_name('hg1_iptv.uc')

class VlanCompiler(unittest.TestCase):
    def run_rules(self, rules, command='render', *, bridges=None, mode='router', network=None,
                  services=None, iptv_installed=True):
        with tempfile.TemporaryDirectory(prefix='hg1-vlan-') as temp:
            p=Path(temp)
            config = {
                'hg1': {'main': {'mode': mode, 'bridge_vlan': bridges},
                        **{str(i): dict(r, **{'.type': 'vlan_rule'}) for i, r in enumerate(rules)}},
                'network': network or {}, 'hg1_services': services or {},
            }
            (p/'uci.uc').write_text('const config = '+json.dumps(config)+""";
            export function cursor() {
                return { get: (p,s,o) => config[p]?.[s]?.[o ?? '.type'], get_all: (p,s) => config[p]?.[s],
                    foreach: function(p,t,cb) {
                        for (let name in keys(config[p] ?? {})) {
                            let row = config[p][name];
                            if (row['.type'] == t) cb({...row, '.name': name});
                        }
                    }
                };
            }""")
            proxy=p/'omcproxy'
            if iptv_installed:
                proxy.touch(mode=0o700)
            (p/'hg1_network.uc').write_text(IPTV.with_name('hg1_network.uc').read_text())
            (p/'hg1_iptv.uc').write_text(IPTV.read_text().replace('/usr/libexec/hg1-omcproxy', str(proxy)))
            return subprocess.run([str(UCODE),'-L',temp+'/*.uc',str(SOURCE),command],text=True,capture_output=True)
    def rule(self, **kw):
        r=dict(enabled='1',direction='downstream',depth='2',outer_proto='802.1ad',outer_vid='100',inner_proto='802.1Q',inner_vid='20',operation='retag_inner',new_vid='30');r.update(kw);return r
    def test_empty_and_disabled_rules_leave_no_filter(self):
        for rules in ([],[{'enabled':'0'}]):
            r=self.run_rules(rules);self.assertEqual(r.returncode,0,r.stderr);self.assertEqual(r.stdout,'')
    def test_inner_retag_normalizes_outer_and_preserves_tci_bits(self):
        r=self.run_rules([self.rule()]);self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('num_of_vlans 2 vlan_id 100 vlan_ethtype 802.1Q cvlan_id 20',r.stdout)
        self.assertIn('vlan modify protocol 802.1ad id 100 pipe action pedit ex munge eth vlan_tci set 30 retain 0x0fff pass',r.stdout)
    def test_multiple_customer_vlans_share_an_outer_tag(self):
        r=self.run_rules([self.rule(),self.rule(inner_vid='21',new_vid='31')]);self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('pref 101',r.stdout);self.assertIn('pref 102',r.stdout)
        self.assertEqual(r.stdout.count('goto chain'),1)
    def test_pop_outer_wildcard_matches_all_inner_vids(self):
        r=self.run_rules([self.rule(operation='pop_outer',inner_vid='')]);self.assertEqual(r.returncode,0,r.stderr)
        self.assertNotIn('cvlan_id',r.stdout);self.assertIn('action vlan pop pass',r.stdout)
    def test_pop_then_retag_inner(self):
        r=self.run_rules([self.rule(operation='pop_retag_inner')]);self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('vlan pop pipe action vlan modify protocol 802.1Q id 30 pass',r.stdout)
    def test_remove_and_add_a_complete_tag_stack(self):
        rules = [self.rule(operation='pop_all'),
                 self.rule(direction='upstream', depth='0', operation='push_qinq',
                           new_vid='300', new_priority='5', new_inner_vid='20', new_inner_priority='3')]
        r = self.run_rules(rules)
        self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('vlan pop pipe action vlan pop pass',r.stdout)
        self.assertIn('vlan push protocol 802.1Q id 20 priority 3 pipe action vlan push protocol 802.1ad id 300 priority 5 pass',r.stdout)
        for invalid in (self.rule(depth='1', operation='pop_all'), self.rule(depth='1', operation='push_qinq'),
                        self.rule(depth='0', operation='push_qinq', new_inner_vid='4095')):
            result = self.run_rules([invalid])
            self.assertNotEqual(result.returncode,0)
            self.assertEqual(result.stdout,'')

    def test_upstream_push_and_outer_retag(self):
        for depth in ('0','1'):
            r=self.run_rules([self.rule(direction='upstream',depth=depth,operation='push_outer',new_proto='802.1ad',new_priority='7')])
            self.assertEqual(r.returncode,0,r.stderr);self.assertIn('gpon0 egress',r.stdout)
            self.assertIn('vlan push protocol 802.1ad id 30 priority 7 pass',r.stdout)
        r=self.run_rules([self.rule(depth='1',operation='retag_outer')]);self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('vlan modify protocol 802.1ad id 30 pass',r.stdout)
    def test_multicast_destination_and_vlan_matches_share_one_rule(self):
        r=self.run_rules([
            self.rule(destination='ipv4_multicast', depth='1', outer_vid='100',
                      operation='retag_outer', new_vid='200'),
            self.rule(destination='ipv6_multicast', direction='upstream'),
        ])
        self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('ingress chain 4094 pref 101 protocol 802.1ad flower skip_hw num_of_vlans 1 '
                      'dst_mac 01:00:5e:00:00:00/ff:ff:ff:80:00:00 vlan_id 100 '
                      'action vlan modify protocol 802.1ad id 200 pass', r.stdout)
        self.assertIn('egress chain 4094 pref 102 protocol 802.1ad flower skip_hw num_of_vlans 2 '
                      'dst_mac 33:33:00:00:00:00/ff:ff:00:00:00:00 vlan_id 100 vlan_ethtype 802.1Q cvlan_id 20',
                      r.stdout)
    def test_invalid_configuration_never_emits_partial_batch(self):
        for mutation in ({'outer_vid':'4095'},{'outer_vid':'20;reboot'},{'direction':'both'},
                         {'depth':'3'},{'depth':'1'}, {'depth':'2','operation':'push_outer'},
                         {'outer_proto':'0x9100'},{'inner_vid':'-1'},{'new_vid':'1\nfilter del'},
                         {'enabled':'yes'},{'destination':'broadcast'},{'depth':'0','operation':'pop_outer'},
                         {'depth':'1','operation':'push_outer','new_priority':'8'}):
            with self.subTest(mutation=mutation):
                r=self.run_rules([self.rule(),self.rule(**mutation)])
                self.assertNotEqual(r.returncode,0);self.assertEqual(r.stdout,'')
    def test_bridge_runs_after_downstream_translation_and_before_upstream_translation(self):
        r=self.run_rules([self.rule(), self.rule(direction='upstream')], bridges=['200','300'])
        self.assertEqual(r.returncode,0,r.stderr)
        for link in ('gpon0', 'eth0'):
            other = 'eth0' if link == 'gpon0' else 'gpon0'
            for protocol in ('802.1Q', '802.1ad'):
                for vid in (200,300):
                    self.assertIn(f'protocol {protocol} flower skip_hw vlan_id {vid} action mirred egress redirect dev {other}',r.stdout)
            self.assertIn(f'dev {link} ingress chain 4093 ',r.stdout)
        self.assertIn('retain 0x0fff pipe action goto chain 4093',r.stdout)
        self.assertIn('ingress chain 4094 pref 500 protocol all matchall skip_hw action goto chain 4093',r.stdout)
        self.assertIn('egress chain 4094 ',r.stdout)
        self.assertIn('retain 0x0fff pass',r.stdout)
        self.assertEqual(self.run_rules([], 'bridges', bridges=['200','300']).stdout,'2\n')
        self.assertEqual(self.run_rules([], bridges=['200'], mode='passthrough').stdout,'')

    def test_a_bridge_cannot_use_a_routed_vlan(self):
        wan = {'wan': {'.type':'interface','device':'gpon0.20','proto':'pppoe','disabled':'1'},
               'hg1_iptv': {'.type': 'interface'}}
        services = {'voice': {'enabled':'1','vid':'40'},
                    'iptv': {'enabled':'1','membership_vid':'60','data_vid':'70'}}
        for vid in ('20','40','60','70'):
            r=self.run_rules([self.rule()], bridges=[vid], network=wan, services=services)
            self.assertNotEqual(r.returncode,0)
            self.assertIn(f'VLAN {vid} is already assigned',r.stderr)
            self.assertEqual(r.stdout,'')
        wan['wan']['proto']='none'
        self.assertEqual(self.run_rules([], bridges=['20'],network=wan).returncode,0)

    def test_bridge_reserves_outer_vid_for_named_and_dotted_qinq(self):
        network = {
            'customer': {'.type': 'device', 'type': '8021q', 'name': 'inet',
                         'ifname': 'provider', 'vid': '20'},
            'service': {'.type': 'device', 'type': '8021ad', 'name': 'provider',
                        'ifname': 'gpon0', 'vid': '400'},
            'wan': {'.type': 'interface', 'proto': 'pppoe'},
        }
        for port in ('gpon0', 'eth0', 'br-lan'):
            network['service']['ifname'] = port
            for device in ('provider', 'provider.20', 'inet', port + '.400.20'):
                network['wan']['device'] = device
                with self.subTest(port=port, device=device):
                    resolved = self.run_rules([], bridges=['400'], network=network)
                    self.assertNotEqual(resolved.returncode, 0)
                    self.assertIn('VLAN 400 is already assigned to wan', resolved.stderr)
                    self.assertEqual(resolved.stdout, '')
                    separate = self.run_rules([], bridges=['20'], network=network)
                    self.assertEqual(separate.returncode, 0, separate.stderr)

    def test_unrelated_or_cyclic_vlan_devices_do_not_reserve_a_bridge(self):
        network = {
            'service': {'.type': 'device', 'type': '8021ad', 'name': 'trunk',
                        'ifname': 'eth1', 'vid': '400'},
            'customer': {'.type': 'device', 'type': '8021q', 'name': 'inet',
                         'ifname': 'trunk', 'vid': '20'},
            'wan': {'.type': 'interface', 'proto': 'dhcp', 'device': 'inet'},
        }
        for parent in ('eth1', 'inet'):
            network['service']['ifname'] = parent
            with self.subTest(parent=parent):
                result = self.run_rules([], bridges=['400'], network=network)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('vlan_id 400 action mirred', result.stdout)

    def test_saved_iptv_settings_allow_direct_bridge_without_active_runtime(self):
        services = {'iptv': {'enabled':'1','membership_vid':'60','data_vid':'70'}}
        for installed in (False, True):
            result = self.run_rules([], bridges=['60', '70'], services=services,
                                    iptv_installed=installed)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('vlan_id 60 action mirred egress redirect dev eth0', result.stdout)
            self.assertIn('vlan_id 70 action mirred egress redirect dev gpon0', result.stdout)

    def test_invalid_duplicate_and_untagged_bridge_vids(self):
        for values in (['0'],['4095'],['3;echo'],['200','0200'],'200',['1']*33):
            with self.subTest(values=values):
                r=self.run_rules([self.rule()],bridges=values)
                self.assertNotEqual(r.returncode,0)
                self.assertEqual(r.stdout,'')

    def test_bounded_rule_count(self):
        r=self.run_rules([self.rule()]*32,'count');self.assertEqual(r.stdout,'32\n')
        r=self.run_rules([self.rule()]*33);self.assertNotEqual(r.returncode,0);self.assertEqual(r.stdout,'')

if __name__=='__main__':unittest.main()
