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

class VlanCompiler(unittest.TestCase):
    def run_rules(self, rules, command='render'):
        with tempfile.TemporaryDirectory(prefix='hg1-vlan-') as temp:
            p=Path(temp)
            (p/'uci.uc').write_text('export function cursor() { return { foreach: function(c,t,cb) { for (let r in '+json.dumps(rules)+') cb(r); } }; }')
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
    def test_bounded_rule_count(self):
        r=self.run_rules([self.rule()]*32,'count');self.assertEqual(r.stdout,'32\n')
        r=self.run_rules([self.rule()]*33);self.assertNotEqual(r.returncode,0);self.assertEqual(r.stdout,'')

if __name__=='__main__':unittest.main()
